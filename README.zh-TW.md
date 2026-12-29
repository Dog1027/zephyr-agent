# ESP32 LLM 硬體 agent

[English](README.md)

在序列埠用一般的話告訴微控制器你想做什麼。板子透過 Wi-Fi 詢問 LLM，LLM 則使用**板子上**的小型 shell
做事：開關腳位、操作 I2C 裝置、設定規則。指令做不到時，LLM 才寫組語程式，由板子自己檢查、組譯，並在 RAM 中執行。
不需要重新燒錄或外部編譯器；電腦上只需要序列埠終端機與 LLM 伺服器。

```
> 超過 65 度開燈，低於 60 度關
  $ rule led on temp -gt 65 off temp -lt 60
  ok: led_rule is running every 100 ms: led on when temp > 65, off when temp < 60
設定好了，超過 65 度開燈，低於 60 度關燈。
```

使用 Zephyr RTOS。韌體訊息為英文，提示詞要求 LLM 以使用者的語言回答。測試過的板子：

| `chip` | Zephyr 板子 | `led` | `button`（BOOT） | I2C SDA、SCL | 不能使用 |
| --- | --- | --- | --- | --- | --- |
| `esp32c6`（預設） | `xiao_esp32c6/esp32c6/hpcore` | GPIO15 | GPIO9 | GPIO22、GPIO23 | GPIO12–13、24–30 |
| `esp32c3` | `esp32c3_devkitc/esp32c3`，也適用 LED 在 GPIO8 的模組 | GPIO8 | GPIO9 | GPIO1、GPIO3 | GPIO12–19 |

## 快速開始

需要上表其中一塊板子，以及相容 OpenAI API、**支援工具呼叫**並接受區域網路連線的 LLM 伺服器。

1. 在 dev container 中開啟專案。
2. 確認 `justfile` 的序列埠與燒錄設定，再編譯、燒錄並開啟聊天：`just run`；另一塊板子用
   `just chip=esp32c3 run`。程式碼相同，每塊板子各自編譯成自己的韌體。
3. 在聊天中輸入：

```
/wifi MyNetwork
/server http://192.168.1.10:52625/v1
/models
/model qwen3.5-dflash2:9b
```

設定會保存在 Flash。**Wi-Fi 密碼以明文儲存。**

| 輸入 | 作用 |
| --- | --- |
| `/wifi`、`/server`、`/models`、`/model` | 設定連線 |
| `/status` | 連線、溫度、腳位、執行中的項目 |
| `/clear` | 清除對話 |
| `/debug on`、`raw`、`off` | 顯示 LLM 的輸入輸出 |
| `! 指令` | 自己執行下列指令（`load` 除外），斷線時也能用 |
| Ctrl-C | 取消請求 |
| 其他文字 | 交給 LLM |

## 運作方式

```
序列埠終端機
   │ USB：只有聊天文字
板子：聊天、shell、白名單、組譯器、程式迴圈
   │ Wi-Fi：HTTP
LLM 伺服器（相容 OpenAI API）
```

1. 提示詞要求 LLM 在缺少必要資訊（例如關閉門檻）時先問，否則直接做。小型模型常會自己選一個數值。
2. 現在要做的事：下指令，看結果，再決定下一個指令。
3. 要持續執行的事：使用 `pin blink`、`input`、`rule` 或 `notify`，之後不需要 LLM 也會繼續執行。
4. 以上都做不到時，才寫組語程式：先 `load`，再用 `call` 或 `start` 執行。

我們信任 LLM 的意圖，但不假設它不會寫錯。所有檢查與詢問都由韌體負責，不依賴 LLM。
只寫在回答文字中的指令不會執行；回答後若板子沒有任何變更，韌體也會標示出來。

## 指令

LLM 只有一個工具 `shell`，參數只有 `command`。名稱與語法比照 LLM 熟悉的 Unix shell 與 U-Boot。

| 指令 | 用途 |
| --- | --- |
| `status` | 輸入、腳位、程式與執行中的項目 |
| `pin PIN on\|off` | 開關輸出腳位一次 |
| `pin PIN blink MS` | 閃爍 |
| `rule PIN on INPUT -gt N off INPUT -lt N` | 依門檻開關腳位，方向可以相反。以腳位當輸入時：`on button -eq 1 off button -eq 0` |
| `input NAME FUNCTION NUMBER...` | 把感測器的數值變成 `rule` 與 `notify` 能用的輸入 |
| `notify INPUT -gt N` | 輸入高於（`-gt`）或低於（`-lt`）門檻時通知使用者 |
| `i2c scan` | 列出連接的裝置 |
| `i2c read ADDR REG [COUNT]` | 最多讀 32 個位元組；8 個以內會附上十進位 |
| `i2c write ADDR REG [BYTE...]` | 寫入，不用填數量。`REG` 可以是 16 位元命令，例如 `2400` |
| `i2c direct_read ADDR [COUNT]` | 不送暫存器，直接讀 |
| `sleep SECONDS` | 等待，例如等量測完成，最多 60 秒 |
| `stop NAME` | 停止執行中的規則、閃爍、通知、輸入或程式 |
| `load <<EOF` … `EOF` | 載入組語程式，但不執行。**一定會先問使用者** |
| `call NAME [NUMBER...]` | 執行一次程式，或韌體函式 |
| `start NAME MS` | 每隔 MS 毫秒執行程式，必須是 10 的倍數 |
| `save NAME`、`rm NAME` | 重開機後保留程式、刪除程式 |
| `boot`、`boot add NAME`、`boot rm LINE` | 每次開機時啟動的項目 |
| `remember [NAME TEXT]`、`forget NAME` | 長期記憶；只輸入 `remember` 會列出全部 |
| `help`、`man asm` | 指令清單、組語手冊 |

* `i2c` 指令的數字都是十六進位。`call` 與 `input` 是十進位，十六進位要加 `0x`。
* 白名單是 `app/src/shell.c` 的 `allowed[]`，也是所有指令共用的唯一一道檢查。`help` 與給 LLM 的說明由同一張表產生。
* 同一支腳的新 `rule` 或 `blink` 會取代舊的。
* devicetree 中標示 `confirm` 的腳位，每次用指令開啟或開始控制前都要使用者同意；關閉則不用。
* 處理同一個要求時，LLM 不能原封不動重複失敗的指令，除非板子在那之後有變更，或是硬體沒有回應。

### 感測器數值

晶片溫度 `temp` 是固定的輸入，其他輸入用 `input` 加入，之後板子每秒讀取一次：

```
! input humidity i2c_read 0x50 0x20 1
! rule led on humidity -gt 70 off humidity -lt 60
```

`status` 會顯示數值。感測器連續失敗 3 次，或 `read_humidity` 被停止時，使用 `humidity` 的項目都會暫停並關閉腳位。
需要計算的數值要用[組語程式](docs/assembly.md)。

### 通知

`notify` 指令、組語的 `call notify`，以及因錯誤而停用的程式都會主動回報。使用者立即看到（等待 LLM 時則在這次回答後顯示），LLM 則在下一句話中看到。
通知**不會**自動觸發 LLM。

### 重開機之後

預設不會自動啟動任何東西。想要保留時，先讓它執行，再加入開機清單，或叫 LLM 加入；LLM 不會主動加：

```
! rule led on temp -gt 65 off temp -lt 60
! boot add led_rule
```

之後每次開機，板子都會依清單順序執行同一條指令。只做一次的指令也能加入，例如 `boot add pin led on`。
程式還需要用 `save` 保存。平常執行時需要同意的項目，加入時也要同意，因為開機時不會再問。

若上次是因為程式當機、卡死，或電壓不足而重開機，這次就不執行清單，並顯示原因。

### 長期記憶

記下裝置的用法，LLM 下次不必重新摸索。可以自己輸入，或叫 LLM 記住；它不會主動記。

```
! remember sht31 at 44: i2c write 44 2400, sleep 0.02, i2c direct_read 44 6. temp = -45 + 175 * raw / 65535
```

最多 8 則、每則 200 bytes，存在 Flash，並放進每次請求。滿了會忘掉最舊的一則並顯示出來。
LLM 寫的內容可能有錯；看到 `ok: remembered …` 才代表真的存了。

## 硬體

**腳位**只寫在 devicetree，也就是 `app/boards/` 中該板子的 overlay。加一個節點，再編譯、燒錄：

```dts
agent-pins {
    compatible = "agent,pins";

    water-pump {                                /* 聊天中的名稱是 water_pump */
        gpios = <&gpio0 10 GPIO_ACTIVE_HIGH>;
        description = "Water pump";             /* 給 LLM 看的說明 */
        confirm;                                /* 開啟前先詢問 */
    };

    door {
        gpios = <&gpio0 2 (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
        description = "Door switch, on while the door is open";
        input;                                  /* 只能讀取 */
    };
};
```

輸出在開機時全部關閉。輸入在 `on` 時是 1，否則是 0，規則、通知與程式都能使用；規則每 20 ms 檢查一次。
預設只開放 LED 與按鈕。不能使用的腳位是給 Flash 與 USB 用的。

**I2C**：100 kHz、3.3 V，腳位見上方表格，匯流排在同一個檔案指定。內建的上拉電阻只適合短線。

## 組語程式

指令不夠用時，LLM 會寫這樣的程式。板子會先顯示內容並詢問，同意後才載入。之後 `call too_hot` 執行一次，
`start too_hot 100` 則每 100 ms 執行一次。

```asm
.func   too_hot                 # 高於 60 度時開燈
        lw   t0, ctx.temp
        li   t1, 60
        li   a0, led
        slt  a1, t1, t0
        call pin_set
        ret
```

板子只接受不會越界的程式：只能用已知的名稱、最多 128 條指令，一次執行約 100 ms 內一定結束，
寫成無窮迴圈也一樣。但它**無法判斷邏輯是否正確**，
危險的硬體請另外加上硬體保護。最多同時執行 8 個程式（包含規則）。一直失敗的程式會被停用；當機或卡死時會重開機。

格式、檢查與執行方式見 [Assembly programs](docs/assembly.md)（英文）。

## 限制

* **只支援 HTTP**，沒有加密與 API 金鑰，只能用在可信任的網路。同網路的人可能看到對話，或假冒 LLM。
  要用雲端模型，就在區域網路內架設代理（例如 LiteLLM、Caddy 或 nginx），由它負責 HTTPS 與 API 金鑰。
* **重開機後，只有開機清單中的項目會執行。** LLM 或 Wi-Fi 斷線時，執行中的項目仍會繼續。
* I2C 只以模擬的 EEPROM 測試過，還沒接過真的感測器。
* 尚未完成：不寫組語就能表達「持續 10 秒」或「早上 7 點」這類條件、由通知觸發 LLM、逐字顯示回答。

## 更多說明（英文）

* [Assembly programs](docs/assembly.md)：組語程式
* [Development](docs/development.md)：加入輸入、指令與板子，評估 LLM，執行測試
