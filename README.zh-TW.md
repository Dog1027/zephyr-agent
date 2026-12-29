# ESP32-C3 LLM 硬體 agent

[English](README.md)

在序列埠用一般的話告訴微控制器你想做什麼。板子透過 Wi-Fi 詢問 LLM，LLM 則使用**板子上**的小型 shell
做事：開關腳位、操作 I2C 裝置、設定規則。指令做不到時，LLM 才寫組語函式，由板子自己檢查、組譯，並在 RAM 中執行。
不需要重新燒錄或外部編譯器；電腦上只需要序列埠終端機與 LLM 伺服器。

```
> 超過 65 度開燈，低於 60 度關
  $ rule led on temp -gt 65 off temp -lt 60
  ok: function led_rule is running every 100 ms: led on when temp > 65, off when temp < 60
設定好了，超過 65 度開燈，低於 60 度關燈。
```

硬體是 ESP32-C3（RV32IMC、約 400 KB SRAM），使用 Zephyr RTOS。韌體訊息為英文，LLM 以使用者的語言回答。

## 快速開始

需要一塊 ESP32-C3 板子，以及相容 OpenAI API、**支援工具呼叫**並接受區域網路連線的 LLM 伺服器。

1. 在 dev container 中開啟專案。
2. 確認 `justfile` 的板子、序列埠與燒錄設定，再編譯、燒錄並開啟聊天：`just run`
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
| `/status` | 連線、溫度、腳位與函式 |
| `/clear` | 清除對話 |
| `/debug on`、`raw`、`off` | 顯示 LLM 的輸入輸出 |
| `! 指令` | 自己執行 shell 指令，斷線時也能用 |
| Ctrl-C | 取消請求 |
| 其他文字 | 交給 LLM |

## 運作方式

```
序列埠終端機
   │ USB：只有聊天文字
ESP32-C3：聊天、shell、白名單、組譯器、函式迴圈
   │ Wi-Fi：HTTP
LLM 伺服器（相容 OpenAI API）
```

1. 缺少必要資訊（例如關閉門檻）時，LLM 會先問；否則直接做。
2. 現在要做的事：下指令，看結果，再決定下一個指令。
3. 要持續執行的事：使用 `pin blink`、`rule` 或 `notify`，之後不需要 LLM 也會繼續執行。
4. 以上都做不到時，才寫組語並以 `load` 載入。

我們信任 LLM 的意圖，但不假設它不會寫錯。所有檢查與詢問都由韌體負責，不依賴 LLM。
只寫在回答文字中的指令不會執行；回答後若板子沒有任何變更，韌體也會標示出來。

## 指令

LLM 只有一個工具 `shell`，參數只有 `command`。名稱與語法比照 LLM 熟悉的 Unix shell 與 U-Boot。

| 指令 | 用途 |
| --- | --- |
| `status` | 輸入、腳位與函式 |
| `pin PIN on\|off` | 開關腳位一次 |
| `pin PIN blink MS` | 閃爍 |
| `rule PIN on INPUT -gt N off INPUT -lt N` | 依門檻開關腳位，方向可以相反 |
| `notify INPUT -gt N` | 輸入高於（`-gt`）或低於（`-lt`）門檻時通知使用者 |
| `i2c scan` | 列出連接的裝置 |
| `i2c read ADDR REG [COUNT]` | 最多讀 32 個位元組；8 個以內會附上十進位 |
| `i2c write ADDR REG [BYTE...]` | 寫入，不用填數量。`REG` 可以是 16 位元命令，例如 `2400` |
| `i2c direct_read ADDR [COUNT]` | 不送暫存器，直接讀 |
| `sleep SECONDS` | 等待，例如等量測完成，最多 60 秒 |
| `load <<EOF` … `EOF` | 執行組語程式，**一定會先問使用者** |
| `kill NAME` | 移除規則或函式 |
| `remember [NAME TEXT]`、`forget NAME` | 長期記憶；只輸入 `remember` 會列出全部 |
| `help`、`man asm` | 指令清單、組語手冊 |

* `i2c` 指令的數字都是十六進位。
* 白名單是 `app/src/shell.c` 的 `allowed[]`，也是所有指令共用的唯一一道檢查。`help` 與給 LLM 的說明由同一張表產生。
* 同一支腳的新規則會取代舊的。
* devicetree 中標示 `confirm` 的腳位，不論用哪個指令開啟，都要使用者同意。
* 失敗的指令不會原封不動再執行一次，除非是硬體沒有回應。

### 通知

`notify` 指令、組語的 `call notify`，以及因錯誤而停用的函式都會主動回報。使用者立即看到，LLM 則在下一句話中看到。
通知**不會**自動觸發 LLM。

### 長期記憶

記下裝置的用法，LLM 下次不必重新摸索。可以自己輸入，或叫 LLM 記住；它不會主動記。

```
! remember sht31 at 44: i2c write 44 2400, sleep 0.02, i2c direct_read 44 6. temp = -45 + 175 * raw / 65535
```

最多 8 則、每則 200 bytes，存在 Flash，並放進每次請求。滿了會忘掉最舊的一則並顯示出來。
LLM 寫的內容可能有錯；看到 `ok: remembered …` 才代表真的存了。

## 硬體

**腳位**只寫在 devicetree，也就是 `app/boards/esp32c3_devkitc.overlay`。加一個節點，再編譯、燒錄：

```dts
agent-pins {
    compatible = "agent,pins";

    water-pump {                                /* 聊天中的名稱是 water_pump */
        gpios = <&gpio0 10 GPIO_ACTIVE_HIGH>;
        description = "Water pump";             /* 給 LLM 看的說明 */
        confirm;                                /* 開啟前先詢問 */
    };
};
```

只支援輸出，開機時全部關閉。GPIO12–19（Flash 與 USB）不能使用。預設只開放 GPIO8 的 LED。

**I2C**：SDA = GPIO1、SCL = GPIO3、100 kHz、3.3 V，在同一個檔案設定。內建的上拉電阻只適合短線。

### 擴充

| 想加入 | 要改的地方 |
| --- | --- |
| 輸入，例如感測器數值 | 一個讀取函式，以及 `inputs.h` 的 `INPUTS` 加一行 |
| 指令 | `app/src/commands/` 加一個檔案、`allowed[]` 加一行，見 `commands/commands.h` |
| Zephyr 內建的 shell 指令 | 開啟它的 `CONFIG_`，`allowed[]` 加一行 |
| 組語可以呼叫的函式 | `calls.c`，以及 `calls.h` 的 `CALLS` 加一行 |
| 其他 LLM API | `llm.h` 的 `llm_request()` |
| 其他 CPU | `app/src/isa/` 加一個實作 `isa.h` 的資料夾，在 `app/CMakeLists.txt` 選用 |

**換板子**需要 `app/boards/` 中的 overlay 與 `.conf`，以及 `justfile` 的設定。換晶片還需要
`app/src/port/<晶片>/port.h`（見 `board.h`）與 `app/Kconfig` 的 `APP_PORT` 預設值。
CPU 必須是 32 位元 RISC-V，除非另外加入指令集。缺少什麼，編譯時會說明。

## 組語函式

```asm
.func   fan_control             # 取代同名的函式
.period 100                     # ms，10 的倍數。沒有這行就只執行一次

        lw   t0, ctx.temp
        li   t1, 60
        blt  t0, t1, cool
        li   a0, fan            # 腳位名稱就是數字
        li   a1, 1
        call pin_set
        ret
cool:
        li   a0, fan
        li   a1, 0
        call pin_set
        ret
```

* **指令**：RV32IM 的子集，加上 `call`，以及回報錯誤的 `fail N`。沒有迴圈、堆疊與副程式。
* **暫存器**：`a0`–`a6`、`t0`–`t6`，以及只能讀的 `zero`。`call` 只會改變存放結果的 `a0`。
* **記憶體**：只能用名稱存取。`ctx.time_ms`、`ctx.temp` 等輸入只能讀；`ctx.s0`–`ctx.s7` 在每次呼叫之間保留。
  全部是 32 位元整數。只執行一次的程式以它們回傳結果。
* **硬體**：只能透過韌體函式。

| 函式 | 參數 | 結果 |
| --- | --- | --- |
| `pin_set` | 腳位、1 開或 0 關 | |
| `pin_get` | 腳位 | 1 開、0 關 |
| `notify` | 數值 | |
| `i2c_read` | 裝置、暫存器、1–3 個位元組 | 數值，先收到的在高位；錯誤為 -1 |
| `i2c_write` | 裝置、暫存器、數值、0–3 個位元組 | 0；錯誤為 -1 |

### 檢查內容

拒收時會附上行號、原因與提示，由 LLM 修正：

```
error: line 7 "call pin_set": UNINIT: pin_set needs 2 arguments, number 2 is not set
```

* 只能使用已知的名稱、指令與暫存器，數值不能超出範圍
* 只能往後面的程式碼跳，結尾必須是 `ret`、`fail` 或 `j`，因此每次呼叫一定會結束
* 暫存器要先寫入才能讀取，呼叫的參數都要設定
* 一支腳同時只屬於一個函式
* 最多 128 條指令

這能保證程式不會越界，**但不保證邏輯正確**。使用者同意前會看到程式內容；危險的硬體請另外加上硬體保護。

### 執行

* 最多 8 個函式、每個 512 bytes，由一個 thread 每 10 ms 一輪呼叫。規則與閃爍也是這種函式。
* 函式連續失敗 3 次就停用並關閉它的腳位，其他函式繼續執行。
* 當機或卡死（watchdog，約 1 秒）時會重開機，並說明是哪個函式。
* 函式只存在 RAM，**重開機後不會載入任何函式**。

## 連線

* 只支援 HTTP，沒有加密與 API 金鑰，只能用在可信任的網路。同網路的人可能看到對話，或假冒 LLM。
* 斷線與伺服器暫時錯誤會重試 3 次。收到完整回答才執行指令，因此重試不會重複動作。
* 對話記憶 20 KB，滿了就捨棄最舊的對話。Wi-Fi 斷線時，函式仍會繼續執行。

**雲端模型**需要區域網路內的代理（例如 LiteLLM、Caddy 或 nginx），由它負責 HTTPS 與 API 金鑰：

```
板子 ──HTTP──> 代理 ──HTTPS＋金鑰──> 雲端 LLM
```

這樣估計可省下 40–50 KB RAM（目前約剩 60 KB），金鑰也不必放在板子上。代理只開放給區域網路，並設定費用上限。

## 評估 LLM

換模型或改提示詞後，先在電腦上評估，再用於板子：

```
just eval qwen3.5-dflash2:9b --repeat 3
```

它在 QEMU 中執行真正的韌體，並連接真正的 LLM。`EXEC` 代表什麼都沒執行，應由提示詞與韌體排除；
`TASK` 代表做錯了，要靠更好的模型改善。題目在 `tests/llm/eval.py`。
要用其他語言提問，就以 `--questions` 指定檔案，例如 `--questions tests/llm/questions.zh-TW.json`。

## 測試

在 dev container 內執行：

| 指令 | 內容 | 需要板子 |
| --- | --- | --- |
| `just test-asm` | 組譯器：與 GNU as 比對、錯誤與隨機的程式 | 否 |
| `just test-json` | JSON 程式碼 | 否 |
| `just test-http` | HTTP 連線，使用假的伺服器 | 否 |
| `just test-qemu` | 函式迴圈，以及與模擬 LLM 的完整對話 | 否 |
| `just board-test selftest` | 在晶片上測試函式迴圈，包含當機 | 是 |
| `just board-test hwtest` | RAM、Flash、溫度、BLE | 是 |

## 尚未完成

* I2C 只以模擬的 EEPROM 測試過，還沒接過真的感測器
* Flash 中的函式庫
* 由通知觸發 LLM
* 逐字顯示回答、整理過長的對話
* 韌體內建 HTTPS（可能）
