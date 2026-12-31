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
板子：聊天、shell、規則、組譯器
   │ Wi-Fi：HTTP
LLM 伺服器（相容 OpenAI API）
```

1. 提示詞要求 LLM 在缺少必要資訊（例如關閉門檻）時先問，否則直接做。小型模型常會自己選一個數值。
2. 現在要做的事：下指令，看結果，再決定下一個指令。
3. 要持續執行的事：建立 `rule`，之後不需要 LLM 也會繼續執行。
4. 以上都做不到時，才寫組語函式。`function call` 執行一次，規則也能使用它。

規則和函式由韌體自己檢查，但執行指令前不會詢問，見 [When the LLM makes mistakes](docs/commands.md#when-the-llm-makes-mistakes)（英文）。

## 指令

LLM 只有一個工具，就是板子的 Zephyr shell。你也能用同樣的指令，前面加 `!`。

| 指令 | 用途 |
| --- | --- |
| `status` | 感測器數值、時間、腳位、規則與函式 |
| `led on leds 0`、`led off leds 0` | 立刻切換輸出 |
| `i2c scan i2c0`、`i2c read ...`、`i2c write ...` | 操作 I2C 裝置 |
| `rule create`、`test`、`rm`、`list` | 之後才發生或持續進行的事 |
| `function load`、`call`、`save`、`rm`、`list` | 組語函式 |
| `memory create`、`rm`、`list` | LLM 該一直記得的事，例如你希望怎麼做 |
| `help`、`COMMAND -h` | 所有指令，以及某個指令的用法 |

要增加 Zephyr 的指令，只要打開它的 `CONFIG_` 選項，見 [Commands of Zephyr](docs/devicetree.md#commands-of-zephyr)（英文）。

### 規則

```
rule create cool  when temp.die_temp -gt 40 for 10 do pin led on else when temp.die_temp -lt 35 do pin led off
rule create door  when button on do pin led on; sleep 30; pin led off
rule create warn  when temp.die_temp -gt 50 do notify it is hot
rule create flash every 10 do pin led on; sleep 2; pin led off
rule create water at 07:00,19:30 mon-fri do pin led on; sleep 30; pin led off
```

* 規則不需要 LLM 也會繼續執行。**`rule create` 的規則重開機後會自動生效**（`after` 除外），`rule test` 的則不會。
* 有 Zephyr 驅動的感測器都能當條件，名稱是「裝置.通道」。組語函式的結果也可以。
* `notify` 會立刻顯示訊息給你。LLM 在你下一句話時才會看到，不會因此自動啟動。
* 要指定幾點執行，先用 `/timezone` 設定一次時區。

完整說明見 [Commands and rules](docs/commands.md)（英文）。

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
        };

        door {
            device = <&door>;
            description = "Door switch, on while the door is closed";
        };
    };
};
```

預設開放 LED、按鈕、晶片溫度、一個類比輸入與 I2C 匯流排。輸出在開機時全部關閉。**任何腳位都不能接超過 3.3 V。**

類比輸入，以及 I2C 或 SPI 的感測器，見 [From the devicetree to the LLM](docs/devicetree.md)（英文）。感測器只要有 Zephyr 驅動，
你和 LLM 都不需要知道位址或暫存器。

### 測試過的硬體

| `chip` | Zephyr 板子 | `led` | `button`（BOOT） | `analog0` | I2C SDA、SCL | 不能使用 |
| --- | --- | --- | --- | --- | --- | --- |
| `esp32c6`（預設） | `xiao_esp32c6/esp32c6/hpcore` | GPIO15 | GPIO9 | GPIO0（D0） | GPIO22、GPIO23 | GPIO12–13、24–30 |
| `esp32c3` | `esp32c3_devkitc/esp32c3`，也適用 LED 在 GPIO8 的模組 | GPIO8 | GPIO9 | GPIO0 | GPIO1、GPIO3 | GPIO12–19 |

不能使用的腳位是給 Flash 與 USB 用的。

## 組語函式

指令不夠用時（例如裝置沒有驅動），LLM 會寫一個函式：輸入數字，回傳一個數字。檢查通過後就會載入，不會詢問；用 `/debug` 可以看到內容。
之後 `function call measure_distance_cm` 執行一次，在規則中它的名稱就像感測器：

```
rule create near when measure_distance_cm -lt 20 do pin led on else pin led off
```

板子只接受不會越界的函式，執行超過約 100 ms 就會停止，寫成無窮迴圈也一樣。但它**無法判斷邏輯是否正確**，
危險的硬體請另外加上硬體保護。

這個範例、格式與檢查方式見 [Assembly functions](docs/assembly.md)（英文）。

## 限制

* **只支援 HTTP**，沒有加密與 API 金鑰，只能用在可信任的網路。同網路的人可能看到對話，或假冒 LLM。
  要用雲端模型，就在區域網路內架設代理（例如 LiteLLM、Caddy 或 nginx），由它負責 HTTPS 與 API 金鑰。
* **重開機後，`rule create` 的規則會全部自動生效**。LLM 或 Wi-Fi 斷線時，規則仍會繼續執行。
* **小型模型常把組語函式寫錯**，例如從脈波長度換算距離的公式。9B 的模型應付大多數指令與規則已經夠用。
  在規則中使用函式之前，請先用 `function call` 執行，確認結果符合實際情況。
* I2C 裝置、外接感測器與 `measure_distance_cm` 只在模擬環境測試過，還沒接過真的硬體。
* 尚未完成：由通知觸發 LLM、逐字顯示回答。

## 更多說明（英文）

* [Commands and rules](docs/commands.md)：所有指令、規則的寫法、重開機後保留什麼
* [Assembly functions](docs/assembly.md)：組語函式
* [From the devicetree to the LLM](docs/devicetree.md)：加入腳位與感測器，以及 LLM 如何得知
* [Development](docs/development.md)：加入輸入、指令與板子，評估 LLM，執行測試
