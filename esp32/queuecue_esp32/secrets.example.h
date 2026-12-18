// 複製這個檔案，改名成 secrets.h，再填上你的手機熱點名稱和密碼
// secrets.h 不會上傳到 GitHub
// 熱點名稱不改的話，ESP32 會直接開自己的 WiFi「QueueCue」（這時候沒有網路，雲端收不到人數）
#pragma once

const char* WIFI_SSID = "你的熱點名稱";
const char* WIFI_PASS = "你的熱點密碼";
