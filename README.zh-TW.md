# zephyr-agent：用一般的話控制硬體

[English](README.md)

在序列埠用一般的話告訴微控制器你想做什麼。板子透過 Wi-Fi 詢問 LLM，LLM 則使用**板子上**的小型 shell
做事：開關腳位、操作 I2C 裝置、設定規則。指令做不到時，LLM 才寫組語函式，由板子自己檢查、組譯，並在 RAM 中執行。
不需要重新燒錄或外部編譯器；電腦上只需要序列埠終端機與 LLM 伺服器。
使用 Zephyr RTOS，試過的板子見[測試過的硬體](#測試過的硬體)。

```
> 超過 40 度持續 10 秒就開燈，低於 35 度關燈
  $ rule create hot when temp.die_temp -gt 40 for 10 do pin led on else when temp.die_temp -lt 35 do pin led off
  ok: hot is active, also after a restart
設定好了，超過 40 度滿 10 秒會開燈，低於 35 度關燈。
```

韌體訊息為英文，提示詞要求 LLM 以使用者的語言回答。

## 快速開始

需要一塊[測試過的板子](#測試過的硬體)，以及相容 OpenAI API、**支援工具呼叫**並接受區域網路連線的 LLM 伺服器。

1. 在 dev container 中開啟專案。
2. 確認 `justfile` 的序列埠與燒錄設定，再編譯、燒錄並開啟聊天：`just run`。這是預設的板子，
   其他板子在 `just` 後面加 `chip=`，例如 `just chip=esp32c3 run`。程式碼相同，每塊板子各自編譯成自己的韌體。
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
| `/timezone +8` | 設定時區，也可以是 `+5:30` |
| `/status` | 連線、感測器數值、腳位、規則與函式 |
| `/clear` | 清除對話 |
| `/debug on`、`raw`、`off` | 顯示 LLM 的輸入輸出 |
| `/help` | 列出這些輸入 |
| `! 指令` | 自己執行下列指令（`function load` 除外），斷線時也能用 |
| Ctrl-C | 取消請求 |
| 其他文字 | 交給 LLM |

## 運作方式

```
序列埠終端機
   │ USB：只有聊天文字
板子：聊天、shell、白名單、規則、組譯器
   │ Wi-Fi：HTTP
LLM 伺服器（相容 OpenAI API）
```

1. 提示詞要求 LLM 在缺少必要資訊（例如關閉門檻）時先問，否則直接做。小型模型常會自己選一個數值。
2. 現在要做的事：下指令，看結果，再決定下一個指令。
3. 要持續執行的事：建立 `rule`，之後不需要 LLM 也會繼續執行。
4. 以上都做不到時，才寫組語函式。`function call` 執行一次，規則也能使用它。

我們信任 LLM 的意圖，但不假設它不會寫錯。所有檢查與詢問都由韌體負責，不依賴 LLM。
只寫在回答文字中的指令不會執行；只有在韌體提醒之後，LLM 仍然只回答一個指令時，才會當作要執行。回答後若板子沒有任何變更，韌體也會標示出來。

## 指令

LLM 只有一個工具 `shell`，參數只有 `command`。它就是板子的 Zephyr shell，有 Zephyr 的指令，也有這個韌體獨有的指令。

| 指令 | 用途 |
| --- | --- |
| `status` | 感測器數值、時間、腳位、規則與函式 |
| `led on DEVICE LED`、`led off DEVICE LED` | Zephyr 內建的指令，立刻切換輸出。例如 `led on leds 0`：編號是 `gpio-leds` 子節點的順序，從 0 開始。規則中則使用名稱 |
| `gpio get DEVICE PIN`、`gpio set DEVICE PIN 0\|1` | Zephyr 操作單一腳位的指令，例如 `gpio get gpio0 9`。預設關閉。用 `CONFIG_GPIO_SHELL=y` 打開後，可以操作晶片的所有腳位，包括 Flash 與 USB 的腳位，見 [From the devicetree to the LLM](docs/devicetree.md#properties)（英文） |
| `rule create NAME when ...`、`every ...`、`at ...`、`after ...` | 之後才發生或持續進行的事，見下方。重開機後仍然有效 |
| `rule test NAME ...` | 同上，但只到重開機為止 |
| `rule rm NAME`、`rule list` | 刪除規則、列出全部規則 |
| `function load <<EOF` … `EOF` | 載入組語函式。**載入一定會先問使用者** |
| `function call NAME [NUMBER...]` | 執行一次載入的函式或韌體函式，並顯示結果。數字也可以是感測器數值，例如 `temp.die_temp`，會四捨五入 |
| `function save NAME`、`function rm NAME` | 重開機後保留載入的函式、刪除它。規則會自動保留它用到的函式 |
| `function list` | 列出所有函式 |
| `memory create NAME TEXT`、`memory rm NAME`、`memory list` | 長期記憶 |
| `help`、`COMMAND -h` | 所有指令，以及某個指令的用法，和一般 Zephyr shell 相同。`rule manual` 說明規則的完整寫法，`function manual` 是組語手冊 |

需要參數的指令，單獨輸入時會顯示用法，例如 `! rule`。

`i2c` 是 Zephyr 內建的指令，你和 LLM 都能用。`i2c0` 是匯流排名稱：

| 指令 | 用途 |
| --- | --- |
| `i2c scan i2c0` | 列出有回應的位址 |
| `i2c read i2c0 ADDR REG [COUNT]`、`i2c read_byte i2c0 ADDR REG` | 最多讀 32 個位元組 |
| `i2c write i2c0 ADDR REG [BYTE...]`、`i2c write_byte i2c0 ADDR REG BYTE` | 寫入，不用填數量。`REG` 可以是 16 位元命令，例如 `2400` |
| `i2c direct_read i2c0 ADDR [COUNT]` | 不送暫存器，直接讀 |

* 要 LLM 操作時，請說明裝置接在 I2C，以及位址和暫存器。注意 Zephyr 會把不是數字的參數當成 0。
* `i2c` 指令的數字都是十六進位。`function call` 是十進位，十六進位要加 `0x`。
* 白名單是 `app/src/shell.c` 的 `allowed[]`，決定能用哪些指令。`led`、`i2c` 還只能操作 devicetree 的 `agent` 節點裡有的東西。每個指令自己帶著說明，也就是給 LLM 的說明。
* devicetree 中標示 `confirm` 的腳位，每次用 `led` 開啟，或建立會用到它的規則、執行函式時，都要使用者同意；關閉則不用。
* 處理同一個要求時，LLM 不能原封不動重複失敗的指令，除非板子在那之後有變更，或是硬體沒有回應。

### 規則

```
rule create night when temp.die_temp -gt 40 and button off do pin led on else pin led off
rule create cool  when temp.die_temp -gt 40 for 10 do pin led on else when temp.die_temp -lt 35 for 5 do pin led off
rule create heat  when temp.die_temp -gt 60 do pin led on else when temp.die_temp -gt 45 do pin led blink 200 else pin led off
rule create door  when button on do pin led on; sleep 30; pin led off
rule create lamp  when button on do pin led toggle
rule create warn  when temp.die_temp -gt 50 do notify it is hot
rule create flash every 10 do pin led on; sleep 2; pin led off
rule create bye   after 10m do pin led off
rule create water at 07:00,19:30 mon-fri do pin led on; sleep 30; pin led off
rule create lunch at 12:00 once do notify time for lunch
rule create dark  when clock -ge 22:00 or clock -lt 06:00 do pin led on else pin led off
```

* **條件**以 `-gt -ge -lt -le -eq -ne` 比較輸入，用 `and`、`or` 連接。腳位用 `on` 或 `off`，感測器用數字，例如 `24.5`，載入的函式則用名稱代表它的結果。`for` 表示條件必須已經持續多久。
* **動作**以 `;` 分隔，有 `pin`、`sleep`、`notify 文字`，以及呼叫函式的 `call 函式 [數字...]`。每次條件成立時執行一次。
* **`else`** 是條件不成立時的動作。有好幾種情況時，以第一個成立的為準。沒有 `else` 時，進行中的動作會做完；
  條件再次成立則重新開始。
* 返回時要用另一個界限，就寫成 `else when`，例如上面的 `cool`。
* **`at`** 每天執行，也可以指定星期幾，或用 `once` 只做一次。條件中的 `clock` 是現在幾點。兩者都要等到知道時間才會動作：
  板子透過 Wi-Fi 對時（`pool.ntp.org`），時區由你用 `/timezone +8` 設定一次。不支援日光節約時間。關機期間錯過的時間不會補做。
* 時間單位是秒，也可以寫 `500ms`、`10m`、`2h`。每 10 ms 檢查一次，但感測器每秒最多讀取一次，條件中的函式也是每秒最多執行一次。
* **好幾條規則可以使用同一支腳，以最後的動作為準。** 用相同的名稱 `rule create` 就取代舊規則。
* `rule rm` 會刪除規則並關閉它的腳位。`after` 與 `once` 的規則做完就自動結束並刪除。

### 感測器數值

只要 Zephyr 有驅動，驅動提供的每個數值都能使用，名稱是「裝置.通道」。每塊板子都有晶片溫度 `temp.die_temp`（°C）與電壓
`analog0.voltage`（V），後者可接光線或土壤濕度感測器：
`rule create dark when analog0.voltage -gt 2 do pin led on`。**電壓絕不能超過 3.3 V。**

**I2C 或 SPI 的感測器**，只要 Zephyr 有驅動，最好寫在 devicetree。例如取名為 `room` 的濕度感測器，就會有
`room.humidity` 與 `room.ambient_temp`，你和 LLM 都不需要知道
位址或暫存器：見[從 devicetree 到 LLM](docs/devicetree.md)（英文）。

背景不會自動讀取：只有規則用到時，以及你送出訊息或指令需要時才讀。感測器連續三次沒有回應時，用到它的規則會關閉腳位並等待。

沒有驅動時，可以用 `i2c` 指令讀寫一次。要在規則中使用它的數值，需要[組語函式](docs/assembly.md#values-for-rules)（英文）。

### 通知

規則中的 `notify`、組語的 `call notify_user`，以及因錯誤而停用的規則都會主動回報。使用者立即看到（等待 LLM 時則在這次回答後顯示），LLM 則在下一句話中看到。
通知**不會**自動觸發 LLM。

### 重開機之後

`rule create` 的規則每次開機都會自動生效，連同它用到的函式。會消失的有：

* `after` 的規則，因為板子不知道還剩多久
* `rule test` 的規則。想試試看時，告訴 LLM 這是測試。如果原本就有同名的規則，重開機或 `rule rm` 之後會恢復原本的。
  想留下測試的版本，就用 `rule create` 再建立一次。
* 只用 `function call` 執行的函式，除非用 `function save NAME` 保存

`once` 的規則如果到時間時板子關著，會改在隔天的同一時間執行。

若上次是因為函式當機、卡死，或電壓不足而重開機，這次就不啟動保存的規則，並顯示原因。

### 長期記憶

記下你希望怎麼做，下次不必重新說明。可以自己輸入，或叫 LLM 記住；它不會主動記。

```
! memory create plants to water them, switch water_pump on for 5 seconds, only if door is closed
```

最多 8 則、每則 200 bytes，存在 Flash，並放進每次請求。滿了會忘掉最舊的一則並顯示出來。
LLM 寫的內容可能有錯；看到 `ok: remembered …` 才代表真的存了。

## 硬體

接了什麼只寫在 devicetree，也就是 `app/boards/` 中該板子的 overlay：硬體照一般 Zephyr 專案的方式寫，再由 `agent` 節點
列出 LLM 能用哪些。改完再編譯、燒錄：

```dts
/ {
    outputs {
        compatible = "gpio-leds";               /* 輸出 */
        pump: pump { gpios = <&gpio0 18 GPIO_ACTIVE_HIGH>; };
    };

    switches {
        compatible = "gpio-keys";               /* 輸入 */
        door: door { gpios = <&gpio0 2 (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>; };
    };

    agent {
        water-pump {                            /* 聊天中的名稱是 water_pump */
            device = <&pump>;
            description = "Water pump";         /* 給 LLM 看的說明 */
            confirm;                            /* 開啟前先詢問 */
        };

        door {
            device = <&door>;
            description = "Door switch, on while the door is closed";
        };
    };
};
```

輸出在開機時全部關閉。輸入在 `on` 時是 1，否則是 0，條件與函式都能使用；條件每 10 ms 檢查一次。
預設開放 LED、按鈕、晶片溫度、一個類比輸入與 I2C 匯流排。不能使用的腳位是給 Flash 與 USB 用的。

**類比輸入**是 `compatible = "voltage-divider"` 的節點，範圍約 0 到 3.3 V。有 Zephyr 驅動程式的**感測器**只要在 `agent`
加一個節點。兩者的範例見 [From the devicetree to the LLM](docs/devicetree.md)。

需要快速取樣時，組語的 `read_analog_mv` 約 33 µs 取樣一次，單位是 mV。

**I2C**：100 kHz、3.3 V，腳位見下方表格，匯流排在同一個檔案指定。內建的上拉電阻只適合短線。

### 測試過的硬體

| `chip` | Zephyr 板子 | `led` | `button`（BOOT） | `analog0` | I2C SDA、SCL | 不能使用 |
| --- | --- | --- | --- | --- | --- | --- |
| `esp32c6`（預設） | `xiao_esp32c6/esp32c6/hpcore` | GPIO15 | GPIO9 | GPIO0（D0） | GPIO22、GPIO23 | GPIO12–13、24–30 |
| `esp32c3` | `esp32c3_devkitc/esp32c3`，也適用 LED 在 GPIO8 的模組 | GPIO8 | GPIO9 | GPIO0 | GPIO1、GPIO3 | GPIO12–19 |

兩種晶片的類比通道 N 都是 GPIO N。ESP32-C6 可用 GPIO0–6（XIAO 上空著的是 D0–D2，GPIO3 給天線使用），ESP32-C3 可用 GPIO0–4，
但不能和 I2C 的腳位重複。

## 組語函式

指令不夠用時，LLM 會寫這樣的函式：輸入數字，回傳一個數字。板子會先顯示內容並詢問，同意後才載入。之後 `function call measure_distance_cm`
執行一次並顯示結果。在規則的條件中，它的名稱就像感測器，規則每秒執行它一次：
`rule create near when measure_distance_cm -lt 20 do pin led on else pin led off`。

```asm
.func   measure_distance_cm     # 超音波感測器 HC-SR04，TRIG 接 d2，ECHO 接 d3
        li   a0, d2             # 觸發：10 us 的脈波
        li   a1, 1
        li   a2, 10
        call send_pulse_us
        li   a0, d3
        li   a1, 1
        li   a2, 30000          # 等待回波，最多 30 ms
        call measure_pulse_us
        bltz a0, bad
        li   t0, 58             # 聲音來回 1 公分需要 58 us
        div  a0, a0, t0         # a0 就是結果
        ret
bad:
        fail 1                  # 沒有回波：沒有結果
```

板子只接受不會越界的函式：只能用已知的名稱、最多 128 條指令，一次執行約 100 ms 內一定結束，
寫成無窮迴圈也一樣。但它**無法判斷邏輯是否正確**，
危險的硬體請另外加上硬體保護。最多同時有 12 條規則。函式一直失敗時，用 `call` 呼叫它的規則會被停用，條件用到它的規則則會等待；當機或卡死時會重開機。

格式、檢查與執行方式見 [Assembly functions](docs/assembly.md)（英文）。

## 限制

* **只支援 HTTP**，沒有加密與 API 金鑰，只能用在可信任的網路。同網路的人可能看到對話，或假冒 LLM。
  要用雲端模型，就在區域網路內架設代理（例如 LiteLLM、Caddy 或 nginx），由它負責 HTTPS 與 API 金鑰。
* **重開機後，`rule create` 的規則會全部自動生效**，包括會開啟 `confirm` 腳位的規則。 LLM 或 Wi-Fi 斷線時，規則仍會繼續執行。
* **小型模型常把組語函式寫錯**，例如從脈波長度換算距離的公式。9B 的模型應付大多數指令與規則已經夠用。
  在規則中使用函式之前，請先用 `function call` 執行，確認結果符合實際情況。
* I2C 裝置、外接感測器與上面的函式只在模擬環境測試過，還沒接過真的硬體。
* 尚未完成：由通知觸發 LLM、逐字顯示回答。

## 更多說明（英文）

* [Assembly functions](docs/assembly.md)：組語函式
* [From the devicetree to the LLM](docs/devicetree.md)：加入腳位與感測器，以及 LLM 如何得知
* [Development](docs/development.md)：加入輸入、指令與板子，評估 LLM，執行測試
