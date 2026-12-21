# QueueCue｜清華校車智慧候車系統

T² Studio（第 6 屆清華學生永續解方提案）的手機介面原型與車端乘載感測器。

**試用網頁：https://romionesy.github.io/queuecue/**

## 怎麼連在一起

```
紅外線 A、B ──► ESP32 算出車上人數
                  │  ESP32 連上手機熱點上網
                  ▼
        公共 MQTT 伺服器（broker.hivemq.com）
                  │  人數一變就送，沒變也每 5 秒送一次
                  ▼
  GitHub Pages 上的網頁 ──► 任何手機用自己的網路打開都看得到
```

ESP32 本身也有一份同樣的網頁：手機和 ESP32 在同一個熱點時，可以打開 OLED 上顯示的 IP 直接看，不經過雲端。

## 資料夾內容

| 位置 | 是什麼 |
|---|---|
| `docs/` | 網站，GitHub Pages 就是發布這個資料夾 |
| `web/` | 網頁的原始檔，要改頁面時改這裡 |
| `esp32/queuecue_esp32/` | 上傳到 ESP32 的程式（v5）。`webpage.h` 是網頁，要跟 `.ino` 放在同一個資料夾 |
| `tools/build.py` | 改完 `web/` 之後，用來重新產生 `docs/` 和 `webpage.h` |
| `手機掃描.png` | 試用網頁的 QR code |

## ESP32 第一次設定

1. **打開手機熱點，設成 2.4GHz**（ESP32 連不到 5GHz）
   - iPhone：設定 → 個人熱點 → 打開「**最大化相容性**」
   - Android：熱點設定 → 頻段選 **2.4GHz**
2. **填熱點名稱和密碼**：把 `esp32/queuecue_esp32/secrets.example.h` 複製一份，改名成 `secrets.h`，填上熱點名稱和密碼。
   `secrets.h` 不會上傳到 GitHub，密碼不會公開。
3. **安裝程式庫**：Arduino IDE 的程式庫管理員搜尋並安裝 `Adafruit SSD1306`、`Adafruit GFX Library`、`PubSubClient`。
4. **上傳**：開發板選 ESP32 Dev Module，**工具 → Partition Scheme 選「Huge APP (3MB No OTA/1MB SPIFFS)」**，再按上傳。沒改的話會出現 `Sketch too big`。
5. **確認**：打開序列埠監控視窗（115200），看到「已連上雲端」就完成了。打開試用網頁，「車上 … 人」旁邊的小圓點會變綠色。

## 頁面上的資訊

| 頁面上的東西 | 從哪裡來 |
|---|---|
| 車上人數、剩餘座位 | **感測器的真實資料** |
| A／B／C 區顏色 | 用剩餘座位算出來（下面有規則） |
| 「車上 … 人」旁邊的小圓點 | 綠色 = 正在收到感測器資料；灰色 = 感測器沒開或沒網路，畫面上是示範資料 |
| 下一班車幾分鐘、距離、地圖上的校車 | **模擬的**，還沒有 GPS |
| 校車時刻表 | 清華校園公車時刻表（2026/10/5～11/7） |

### A／B／C 區怎麼算

校車 30 人，每區 10 人。剩餘座位假設是 15：

- A 區（排第 1–10 位）：10 人全部上得去 → 綠色「高機率可上車」
- B 區（排第 11–20 位）：只有前 5 人上得去 → 黃色「可能可上車」
- C 區（排第 21 位以後）：上不去 → 紅色「建議搭下一班」

容量和每區人數在 `.ino` 最上面的 `BUS_CAPACITY`、`ZONE_SIZE`，改完重新上傳就好，頁面會自動跟著改。

## 沒有熱點的時候

`secrets.h` 沒填，或等 20 秒還連不上熱點，ESP32 會自己開一個 WiFi：

- 名稱 `QueueCue`，密碼 `queuecue`
- 手機連上這個 WiFi 後打開 `http://192.168.4.1`

這時候 ESP32 沒有網路，GitHub 上的網頁收不到人數。

## 改頁面之後

只改 `.ino` 的話不用做這步。改了 `web/` 裡的東西，要重新產生 `docs/` 和 `webpage.h`：

```
pip install fonttools brotli
python tools/build.py
```

然後把 `docs/` 推上 GitHub，網站約 1 分鐘後更新；ESP32 那份要重新上傳。

**換時刻表**：原圖放在 `tools/timetable/`。把新圖縮成寬 1100 像素的 WebP，取代 `web/assets/timetable-up.webp`、`timetable-down.webp`，再跑上面那行。

**雲端頻道**：網頁和 ESP32 用 `queuecue-t2s-7f3k9q/bus1` 這個頻道傳資料，兩邊的 `MQTT_TOPIC` 要一樣。這是公共伺服器，知道頻道名稱的人都看得到人數，所以不要傳任何私人資料。

## 字型

台灣珍珠體（[max32002/TaiwanPearl](https://github.com/max32002/TaiwanPearl)，SIL Open Font License 1.1，授權全文在 `tools/fonts/OFL.txt`）。打包時只留下頁面用到的字，頁面加了新的中文字一定要重跑 `build.py`，不然新字會變成系統字型。
