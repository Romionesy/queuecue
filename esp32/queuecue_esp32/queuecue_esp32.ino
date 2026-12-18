// QueueCue：ESP32 紅外線上下車人數計數器 + OLED + 手機頁面（v5）
// 感測器 A（GPIO25）：靠車外側   感測器 B（GPIO26）：靠車內側
// OLED：VCC→3V3  GND→GND  SCL→GPIO22  SDA→GPIO21
// 需要的程式庫：Adafruit SSD1306、Adafruit GFX Library、PubSubClient
// 上傳前：工具 → Partition Scheme 選「Huge APP (3MB No OTA/1MB SPIFFS)」
//   （頁面加了時刻表圖片，預設的空間放不下）
//
// v5 新增：連上手機熱點後，把車上人數送到雲端（公共 MQTT 伺服器）
//   GitHub 上的網頁 https://romionesy.github.io/queuecue/ 會從雲端讀人數，任何網路都能看
//   熱點名稱和密碼寫在 secrets.h（這個檔案不會上傳到 GitHub）
//
// v4 的功能都還在：
//   同一個熱點的手機也可以打開 http://queuecue.local 或 OLED 上顯示的 IP
//   沒填熱點或連不上熱點時，ESP32 會自己開一個叫 QueueCue 的 WiFi（密碼 queuecue），網址 http://192.168.4.1
//   （這時候沒有網路，GitHub 上的網頁讀不到人數）
//
// 計數方式跟 v3 一樣：
//   A 進 B 出 = 上車；B 進 A 出 = 下車；同一側進出 = 折返，不計。
// 歸零：長按板子上的 BOOT 鍵 2 秒

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <PubSubClient.h>
#include <time.h>
#include "webpage.h"   // 手機頁面（由 tools/build.py 產生）
#include "secrets.h"   // WIFI_SSID、WIFI_PASS

const int BUS_CAPACITY = 30;   // 校車可載人數
const int ZONE_SIZE    = 5;    // 候車區 A、B、C 各可排幾人

// ===== 雲端：要跟 web/index.html 裡的 MQTT_TOPIC 一樣 =====
const char* MQTT_HOST  = "broker.hivemq.com";
const int   MQTT_PORT  = 1883;
const char* MQTT_TOPIC = "queuecue-t2s-7f3k9q/bus1";

// ===== 一般不用改 =====
const char* HOSTNAME     = "queuecue";   // 網址 http://queuecue.local
const char* AP_SSID      = "QueueCue";   // 連不上熱點時，自己開的 WiFi
const char* AP_PASS      = "queuecue";
const unsigned long WIFI_TIMEOUT_MS = 20000;   // 等熱點多久
const unsigned long SHOW_IP_MS      = 20000;   // OLED 顯示 IP 多久

Adafruit_SSD1306 display(128, 64, &Wire, -1);
WebServer server(80);

const int PIN_A = 25;
const int PIN_B = 26;
const int PIN_RESET_BTN = 0;               // 板子上的 BOOT 鍵

// ===== 可以調整的參數 =====
const unsigned long DEBOUNCE_MS   = 20;    // 去彈跳
const unsigned long CLEAR_MS      = 200;   // 兩道光都恢復多久才算這個人走完
                                           //   太短：一個人可能被拆成兩次
                                           //   太長：前後緊貼的兩個人可能被併成一次
const unsigned long RESET_HOLD_MS = 2000;  // 長按 BOOT 多久歸零

int countIn = 0, countOut = 0, onBoard = 0;

enum Side { SIDE_NONE, SIDE_A, SIDE_B };

bool inEvent = false;
Side entrySide = SIDE_NONE;
Side lastSingle = SIDE_NONE;   // 最後一次「只有一邊被遮」是哪一邊
bool lastWasBoth = false;      // 光恢復前的最後狀態是不是兩邊都被遮
unsigned long eventStart = 0;
unsigned long clearSince = 0;
bool clearing = false;

// 去彈跳
bool stableA = false, stableB = false;
bool rawA = false, rawB = false;
unsigned long changeA = 0, changeB = 0;

// WiFi 狀態
enum NetState { NET_CONNECTING, NET_STA, NET_AP };
NetState netState = NET_CONNECTING;
unsigned long wifiStart = 0;
unsigned long ipShownSince = 0;
String ipText;

bool readBroken(int pin) {
  return digitalRead(pin) == LOW;   // 被遮住時輸出 LOW
}

void updateInputs(unsigned long now) {
  bool a = readBroken(PIN_A);
  bool b = readBroken(PIN_B);
  if (a != rawA) { rawA = a; changeA = now; }
  if (b != rawB) { rawB = b; changeB = now; }
  if (now - changeA > DEBOUNCE_MS) stableA = rawA;
  if (now - changeB > DEBOUNCE_MS) stableB = rawB;
}

void report() {
  Serial.printf("上車:%d  下車:%d  車上:%d\n", countIn, countOut, onBoard);
}

void finishEvent(unsigned long now) {
  // 光是兩邊同時放開的（很快地走過），就當作從進來的另一側離開
  Side exitSide = lastSingle;
  if (lastWasBoth) {
    if (entrySide == SIDE_A) exitSide = SIDE_B;
    else if (entrySide == SIDE_B) exitSide = SIDE_A;
  }

  if (entrySide == SIDE_A && exitSide == SIDE_B) {
    countIn++;
    onBoard++;
    report();
  } else if (entrySide == SIDE_B && exitSide == SIDE_A) {
    countOut++;
    if (onBoard > 0) onBoard--;   // 車上人數不會變成負的
    report();
  } else if (entrySide != SIDE_NONE && entrySide == exitSide) {
    Serial.println("折返，不計");
  } else {
    Serial.println("無法判斷方向，不計");
  }
}

void updateCounter(unsigned long now) {
  bool a = stableA, b = stableB;
  bool any = a || b;

  if (!inEvent) {
    if (any) {
      inEvent = true;
      eventStart = now;
      clearing = false;
      if (a && !b)      entrySide = SIDE_A;
      else if (b && !a) entrySide = SIDE_B;
      else              entrySide = SIDE_NONE;  // 兩邊同時被遮，分不出從哪來
      lastSingle = entrySide;
      lastWasBoth = a && b;
    }
    return;
  }

  // 事件進行中
  if (any) {
    clearing = false;
    if (a && !b)      lastSingle = SIDE_A;
    else if (b && !a) lastSingle = SIDE_B;
    lastWasBoth = a && b;
  } else {
    if (!clearing) { clearing = true; clearSince = now; }
    if (now - clearSince >= CLEAR_MS) {
      finishEvent(now);
      inEvent = false;
    }
  }
}

void checkResetButton(unsigned long now) {
  static unsigned long pressStart = 0;
  static bool pressed = false, done = false;
  bool down = digitalRead(PIN_RESET_BTN) == LOW;

  if (down && !pressed) { pressed = true; pressStart = now; done = false; }
  if (!down) { pressed = false; }

  if (pressed && !done && now - pressStart >= RESET_HOLD_MS) {
    countIn = countOut = onBoard = 0;
    done = true;
    Serial.println("已歸零");
  }
}

// ===== WiFi 與網頁 =====

void handleRoot() {
  server.sendHeader("Content-Encoding", "gzip");
  server.sendHeader("Cache-Control", "no-cache");
  server.send_P(200, "text/html; charset=utf-8", (const char*)WEBPAGE_GZ, WEBPAGE_GZ_LEN);
}

// 手機頁面每秒來讀一次
void handleData() {
  char json[160];
  snprintf(json, sizeof(json),
           "{\"onBoard\":%d,\"capacity\":%d,\"zoneSize\":%d,\"in\":%d,\"out\":%d,\"a\":%d,\"b\":%d}",
           onBoard, BUS_CAPACITY, ZONE_SIZE, countIn, countOut, stableA ? 1 : 0, stableB ? 1 : 0);
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", json);
}

void sendImage(const uint8_t* data, size_t len) {
  server.sendHeader("Cache-Control", "max-age=86400");
  server.send_P(200, "image/webp", (const char*)data, len);
}

void startServer() {
  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/assets/timetable-up.webp",   [] { sendImage(TIMETABLE_UP_WEBP, TIMETABLE_UP_WEBP_LEN); });
  server.on("/assets/timetable-down.webp", [] { sendImage(TIMETABLE_DOWN_WEBP, TIMETABLE_DOWN_WEBP_LEN); });
  server.onNotFound(handleRoot);
  server.begin();
}

void showIp(IPAddress ip) {
  ipText = ip.toString();
  ipShownSince = millis();
  Serial.printf("手機打開：http://%s 或 http://%s.local\n", ipText.c_str(), HOSTNAME);
}

// ===== 雲端 =====
// 人數變了馬上送，沒變也每 5 秒送一次，網頁靠這個判斷感測器還在不在線上

WiFiClient cloudNet;
PubSubClient mqtt(cloudNet);
char topicState[96], topicStatus[96];

void publishState() {
  char json[160];
  snprintf(json, sizeof(json),
           "{\"onBoard\":%d,\"capacity\":%d,\"zoneSize\":%d,\"ts\":%ld}",
           onBoard, BUS_CAPACITY, ZONE_SIZE, (long)time(nullptr));
  mqtt.publish(topicState, json, true);
}

// 跑在 ESP32 的另一個核心：雲端連不上或很慢，也不會讓計數漏掉人
void cloudTask(void*) {
  configTime(8 * 3600, 0, "pool.ntp.org", "time.google.com");
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setKeepAlive(15);
  char clientId[32];
  snprintf(clientId, sizeof(clientId), "queuecue-%08lx", (unsigned long)ESP.getEfuseMac());

  unsigned long lastTry = 0, lastPub = 0;
  int lastSent = -1;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (!mqtt.connected()) {
      if (millis() - lastTry > 5000) {
        lastTry = millis();
        // 斷線時伺服器會自動幫忙發 offline
        if (mqtt.connect(clientId, topicStatus, 0, true, "offline")) {
          mqtt.publish(topicStatus, "online", true);
          lastSent = -1;
          Serial.println("已連上雲端");
        }
      }
    } else {
      mqtt.loop();
      if (onBoard != lastSent || millis() - lastPub > 5000) {
        publishState();
        lastSent = onBoard;
        lastPub = millis();
      }
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

void startCloud() {
  snprintf(topicState, sizeof(topicState), "%s/state", MQTT_TOPIC);
  snprintf(topicStatus, sizeof(topicStatus), "%s/status", MQTT_TOPIC);
  xTaskCreatePinnedToCore(cloudTask, "cloud", 8192, nullptr, 1, nullptr, 0);
}

// 不會卡住：每次 loop 只檢查一下狀態
void updateWifi(unsigned long now) {
  if (netState != NET_CONNECTING) return;

  if (WiFi.status() == WL_CONNECTED) {
    netState = NET_STA;
    Serial.printf("已連上熱點 %s\n", WIFI_SSID);
    showIp(WiFi.localIP());
    startServer();
    startCloud();
  } else if (now - wifiStart > WIFI_TIMEOUT_MS) {
    Serial.println("連不上熱點");
    startOwnWifi();
  }
}

void startOwnWifi() {
  netState = NET_AP;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.printf("開自己的 WiFi：%s（密碼 %s）\n", AP_SSID, AP_PASS);
  showIp(WiFi.softAPIP());
  startServer();
}

// 畫面：中間大數字 = 車上人數；底部 A、B 方塊 = 兩道光狀態（實心 = 被遮住）
// 開機時底部先顯示 WiFi 狀態和網址，20 秒後換回 A、B
void drawScreen(unsigned long now) {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  // 車上人數，置中
  char buf[6];
  snprintf(buf, sizeof(buf), "%d", onBoard);
  display.setTextSize(5);                         // 每個字 30x40 像素
  int w = strlen(buf) * 30 - 5;
  display.setCursor((128 - w) / 2, 4);
  display.print(buf);

  display.setTextSize(1);
  const char* line = nullptr;
  if (netState == NET_CONNECTING) line = "WiFi...";
  else if (now - ipShownSince < SHOW_IP_MS) line = ipText.c_str();

  if (line) {
    display.setCursor((128 - (int)strlen(line) * 6) / 2, 54);
    display.print(line);
  } else {
    // A、B 狀態
    display.setCursor(36, 54);
    display.print("A");
    if (stableA) display.fillRect(44, 53, 9, 9, SSD1306_WHITE);
    else         display.drawRect(44, 53, 9, 9, SSD1306_WHITE);
    display.setCursor(74, 54);
    display.print("B");
    if (stableB) display.fillRect(82, 53, 9, 9, SSD1306_WHITE);
    else         display.drawRect(82, 53, 9, 9, SSD1306_WHITE);
  }

  display.display();
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_A, INPUT_PULLUP);
  pinMode(PIN_B, INPUT_PULLUP);
  pinMode(PIN_RESET_BTN, INPUT_PULLUP);

  Wire.begin(21, 22);  // SDA, SCL
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("找不到 OLED，檢查接線或位址（0x3C / 0x3D）");
  }
  drawScreen(millis());
  Serial.println("計數器啟動（v4）");

  // 熱點名稱還沒改：不用等，直接開自己的 WiFi
  if (strcmp(WIFI_SSID, "你的熱點名稱") == 0) {
    startOwnWifi();
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  wifiStart = millis();
}

void loop() {
  unsigned long now = millis();
  updateInputs(now);
  updateCounter(now);
  checkResetButton(now);
  updateWifi(now);
  if (netState != NET_CONNECTING) server.handleClient();

  static unsigned long lastDraw = 0;
  if (now - lastDraw > 100) {
    lastDraw = now;
    drawScreen(now);
  }
}
