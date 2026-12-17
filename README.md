# 台灣電台（Taiwan Radio）

把 FoloToy AI Passport 工牌變成一台聽台灣網路電台的小收音機。全繁體中文畫面，用手機掃 QR 就能設定 Wi-Fi，開機自動播放。

> 這是社群自製的玩法，不是 FoloToy 官方產品，也跟各電台沒有合作關係。節目來自各電台公開的官方直播。

## 功能

- 12 個台灣電台，分新竹、新聞、音樂、綜合、英語、客家
- 第一次開機開出熱點「台灣電台-XXXX」，手機掃畫面上的 QR 連上後，在網頁填家裡的 Wi-Fi
- 開機自動連 Wi-Fi，接著播上次聽的台
- 記住上次的台和音量
- 斷網自己重連，電台連不上會自動重試
- 播放 MP3 與 AAC（含 HE-AAC 串流的核心頻段）
- 播放畫面有頻率刻度、跳動的音量柱，調音量時跳出音量條

## 電台

| 分組 | 電台 |
| --- | --- |
| 新竹 | IC之音竹科廣播、新竹之音、竹塹廣播 |
| 新聞 | 中廣新聞網、九八新聞台 |
| 音樂 | 中廣流行網 |
| 綜合 | 飛碟電台 |
| 英語 | ICRT |
| 客家 | 講客廣播電臺、寶島客家廣播、苗栗客家文化、新客家廣播 |

電台網址在 `main/stations.c`。電台更換串流網址時，這裡要跟著改。

## 按鍵

| 按鍵 | 播放畫面 | 選單 |
| --- | --- | --- |
| 上／下 短按 | 換台 | 移動選項 |
| 上／下 按住 | 調音量 | — |
| 中鍵 短按 | 暫停／繼續 | 確定 |
| 中鍵 長按 | 開選單 | — |

選單有「重新設定 Wi-Fi」「關於這台電台」「回到電台」。

## 設定 Wi-Fi

1. 工牌畫面會顯示 QR 和熱點名稱「台灣電台-XXXX」
2. 手機掃 QR（或在 Wi-Fi 設定裡選這個熱點），連上後會自動跳出設定頁；沒跳出來就用瀏覽器開 `http://192.168.4.1`
3. 選家裡的 Wi-Fi、輸入密碼、按儲存，工牌連上後就開始播

注意：

- 只支援 2.4 GHz 的 Wi-Fi
- 要先在網頁登入的 Wi-Fi（很多學校、公司、旅館的網路）不能用
- Wi-Fi 密碼只存在工牌裡，不會送到其他地方

## 安裝

用電腦的 Chrome 或 Edge 開 FoloToy 官方的網頁燒錄工具 <https://ai-passport.folotoy.cn/tools/web-flasher/>，接上工牌後選本地韌體 `FoloToy-AI-Passport-full.bin` 燒錄。

整包韌體從 `0x0` 寫到約 `0x270000`，會蓋掉工牌上原本的玩法和它存的設定。

## Flash 分區

```text
nvs        0x9000    24 KB    Wi-Fi、上次的台、音量
phy_init   0xF000     4 KB
factory    0x10000    4 MB    程式（約 2.5 MB）
```

分區只用到 `0x410000`。工牌出廠時在 `0x410000` 以後放了裝置身分和復原安裝器，這個玩法刻意不碰那一段，`tests/test_tw_partitions.py` 會擋住超過的設定。

## 記憶體

ESP32-C3 沒有 PSRAM，播放 AAC 時記憶體最緊：

- AAC 解碼器約 45 KB，網路串流緩衝 20 KB
- 關掉 Wi-Fi 的 IRAM 加速（`CONFIG_ESP_WIFI_IRAM_OPT`、`CONFIG_ESP_WIFI_RX_IRAM_OPT`），播放中還留 40 KB 以上可用
- HE-AAC 的高頻擴充（SBR）要再多約 30 KB，所以只解核心頻段，高音到約 10 kHz；工牌的小喇叭本來就放不出更高的音

## 自己建置

需要 ESP-IDF 5.5.3。

```bash
idf.py set-target esp32c3
idf.py build
idf.py merge-bin -o FoloToy-AI-Passport-full.bin
./tools/validate.sh --static
```

主要程式：

| 檔案 | 內容 |
| --- | --- |
| `main/main.c` | 啟動順序、按鍵、狀態更新 |
| `main/radio_logic.c` | 畫面與按鍵的狀態機（純 C，有電腦端測試） |
| `main/net.c` | Wi-Fi 連線、重連、設定熱點 |
| `main/portal.c`、`main/portal.html` | 手機設定頁與自動跳出設定頁用的 DNS |
| `main/player.c` | 串流下載、MP3／AAC 解碼、播放 |
| `main/ui.c` | LVGL 畫面 |
| `main/stations.c` | 電台清單 |
| `tests/test_tw_radio.c` | 狀態機、電台清單、表單解析、格式判斷的測試 |

## 授權與來源

- 程式以 FoloToy AI Passport 官方範本為基礎，MIT 授權（見 `LICENSE`）
- 字型：jf open 粉圓 2.1，SIL Open Font License 1.1（見 `assets/fonts/LICENSE-jf-openhuninn.txt`）
- 音訊解碼：Espressif `esp_audio_codec`（Espressif Modified MIT License）
- 電台節目的著作權屬於各電台，本玩法只播放公開的直播串流，不錄音、不轉傳

## 還沒做

- 警廣、原住民族電台、台北電台等 HLS 格式的台
- 依縣市選台、待機時鐘、最近收聽
