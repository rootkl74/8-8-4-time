#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <Adafruit_NeoPixel.h>
#include <ESP8266WebServer.h>
#include <EEPROM.h>
#include <TimeLib.h>
#include <WiFiUdp.h>

// ===== НАСТРОЙКИ =====
const int MATRIX_WIDTH   = 8;
const int MATRIX_HEIGHT  = 8;
const int NUM_TILES      = 4;
const int LED_PIN        = D4;
const uint8_t BRIGHTNESS = 60;

const int SCREEN_WIDTH   = NUM_TILES * MATRIX_WIDTH;
const int NUM_PIXELS     = MATRIX_WIDTH * MATRIX_HEIGHT * NUM_TILES;

// Wi-Fi и NTP
const char* KNOWN_SSIDS[] = { "Root_HOME", "Root_home" };
const int NUM_KNOWN_SSIDS = 2;
const char* COMMON_PASSWORD = "rootrootroot19821609";
const char* AP_SSID = "ClockAP";
const char* AP_PASS = "12345678";
const char* NTP_SERVER = "pool.ntp.org";

// Адреса EEPROM
const int WIFI_FLAG_ADDR = 0;
const int WIFI_SSID_ADDR = 1;
const int WIFI_PASS_ADDR = 33;
const int BRIGHTNESS_ADDR = 97;
const int COLOR_ADDR = 98;  // Адрес для хранения цвета
const int UTC_OFFSET_ADDR = 101;  // Адрес для хранения часового пояса

const int MAX_SSID_LEN = 32;
const int MAX_PASS_LEN = 64;

// Глобальные переменные
Adafruit_NeoPixel strip(NUM_PIXELS, LED_PIN, NEO_GRB + NEO_KHZ800);
ESP8266WebServer server(80);
char savedSSID[MAX_SSID_LEN];
char savedPass[MAX_PASS_LEN];
uint8_t brightness = BRIGHTNESS;
uint8_t red = 255, green = 180, blue = 50;  // Цвет по умолчанию - оранжевый
int utcOffset = 3;  // UTC+3 (Москва) по умолчанию
IPAddress localIP;
bool shouldServeWiFi = false;
bool colonVisible = true;
WiFiUDP udp;
unsigned int localPort = 2390;
bool timeSynced = false;

// Шрифт 5x8 (только цифры) - оригинальный шрифт
const byte font5x8[][5] PROGMEM = {
  {0x7e, 0x81, 0x81, 0x81, 0x7e}, // 0
  {0x00, 0x84, 0x82, 0xff, 0x80}, // 1
  {0xe2, 0x91, 0x91, 0x91, 0x8e}, // 2
  {0x42, 0x91, 0x91, 0x91, 0x6e}, // 3
  {0x0f, 0x10, 0x10, 0x10, 0xff}, // 4
  {0x4e, 0x91, 0x91, 0x91, 0x61}, // 5
  {0x7e, 0x91, 0x91, 0x91, 0x62}, // 6
  {0x06, 0x01, 0x01, 0x01, 0xff}, // 7
  {0x76, 0x89, 0x89, 0x89, 0x76}, // 8
  {0x46, 0x89, 0x89, 0x89, 0x7e}  // 9
};

// NTP пакет
const int NTP_PACKET_SIZE = 48;
byte packetBuffer[NTP_PACKET_SIZE];

// XY-координаты (сдвинуто на 1 пиксель вправо)
int XY(int x, int y) {
  x += 1;  // Сдвиг на 1 пиксель вправо
  if (x < 0 || x >= SCREEN_WIDTH || y < 0 || y >= 8) return -1;
  int tile = x / MATRIX_WIDTH;
  int local_x = x % MATRIX_WIDTH;
  int pos = y * MATRIX_WIDTH + local_x;
  return tile * 64 + pos;
}

// Отрисовка цифры 5x8
void drawDigit(int digit, int x, uint32_t color) {
  if (digit < 0 || digit > 9) return;
  for (int col = 0; col < 5; col++) {
    byte bits = pgm_read_byte(&font5x8[digit][col]);
    for (int row = 0; row < 8; row++) {
      if (bits & (1 << row)) {
        int px = x + col;
        int py = row;
        if (px >= 0 && px < SCREEN_WIDTH && py < 8) {
          strip.setPixelColor(XY(px, py), color);
        }
      }
    }
  }
}

// Отрисовка двоеточия как двух квадратов 2x2 пикселя с расстоянием 4 пикселя
void drawColon(uint32_t color) {
  if (!colonVisible) return;
  
  // Первый квадрат 2x2 пикселя (верхний)
  strip.setPixelColor(XY(14, 1), color);
  strip.setPixelColor(XY(14, 2), color);
  
  // Второй квадрат 2x2 пикселя (нижний) - расстояние 4 пикселя от верхнего
  strip.setPixelColor(XY(14, 5), color);
  strip.setPixelColor(XY(14, 6), color);
}

// Отображение времени
void displayTime() {
  strip.clear();
  uint32_t color = strip.Color(red, green, blue);
  
  int displayHour = hour();
  int displayMinute = minute();
  
  // Часы (координаты без дополнительного сдвига - сдвиг через XY())
  drawDigit(displayHour / 10, 0, color);    // Первая цифра часов
  drawDigit(displayHour % 10, 6, color);    // Вторая цифра часов
  
  // Двоеточие
  drawColon(color);
  
  // Минуты
  drawDigit(displayMinute / 10, 18, color); // Первая цифра минут
  drawDigit(displayMinute % 10, 24, color); // Вторая цифра минут
  
  strip.show();
}

// Служебные функции Wi-Fi
bool loadWiFiSettings() {
  EEPROM.begin(512);
  if (EEPROM.read(WIFI_FLAG_ADDR) != 1) {
    EEPROM.end();
    return false;
  }
  int len = EEPROM.read(WIFI_SSID_ADDR);
  if (len == 0 || len >= MAX_SSID_LEN) {
    EEPROM.end();
    return false;
  }
  for (int i = 0; i < len; i++) savedSSID[i] = EEPROM.read(WIFI_SSID_ADDR + 1 + i);
  savedSSID[len] = '\0';
  len = EEPROM.read(WIFI_PASS_ADDR);
  if (len > MAX_PASS_LEN) len = MAX_PASS_LEN;
  for (int i = 0; i < len; i++) savedPass[i] = EEPROM.read(WIFI_PASS_ADDR + 1 + i);
  savedPass[len] = '\0';
  EEPROM.end();
  return true;
}

void saveWiFiSettings() {
  EEPROM.begin(512);
  EEPROM.write(WIFI_FLAG_ADDR, 1);
  int len = strlen(savedSSID);
  EEPROM.write(WIFI_SSID_ADDR, len);
  for (int i = 0; i < len; i++) EEPROM.write(WIFI_SSID_ADDR + 1 + i, savedSSID[i]);
  len = strlen(savedPass);
  EEPROM.write(WIFI_PASS_ADDR, len);
  for (int i = 0; i < len; i++) EEPROM.write(WIFI_PASS_ADDR + 1 + i, savedPass[i]);
  EEPROM.commit();
  EEPROM.end();
}

// Загрузка настроек цвета
void loadColorSettings() {
  EEPROM.begin(512);
  red = EEPROM.read(COLOR_ADDR);
  green = EEPROM.read(COLOR_ADDR + 1);
  blue = EEPROM.read(COLOR_ADDR + 2);
  // Проверка на корректные значения
  if (red == 255 && green == 255 && blue == 255) { // Значение по умолчанию при первом запуске
    red = 255; green = 180; blue = 50; // Оранжевый
  }
  EEPROM.end();
}

// Сохранение настроек цвета
void saveColorSettings() {
  EEPROM.begin(512);
  EEPROM.write(COLOR_ADDR, red);
  EEPROM.write(COLOR_ADDR + 1, green);
  EEPROM.write(COLOR_ADDR + 2, blue);
  EEPROM.commit();
  EEPROM.end();
}

// Загрузка часового пояса
void loadUtcOffset() {
  EEPROM.begin(512);
  utcOffset = EEPROM.read(UTC_OFFSET_ADDR);
  // Проверка на допустимый диапазон (-12 до +14)
  if (utcOffset < 128) {
    // Положительное значение (0-127)
    if (utcOffset > 14) utcOffset = 3; // По умолчанию UTC+3
  } else {
    // Отрицательное значение (128-255)
    if (utcOffset < 116) utcOffset = 3; // По умолчанию UTC+3
  }
  EEPROM.end();
}

// Сохранение часового пояса
void saveUtcOffset() {
  EEPROM.begin(512);
  EEPROM.write(UTC_OFFSET_ADDR, utcOffset);
  EEPROM.commit();
  EEPROM.end();
}

// Отправка NTP-пакета
void sendNTPpacket() {
  memset(packetBuffer, 0, NTP_PACKET_SIZE);
  
  // Первый байт - режим (режим клиента)
  packetBuffer[0] = 0b11100011;   // LI = 3 (not synchronized), Version = 4, Mode = 3 (client)
  
  // Отправка пакета на NTP-сервер
  udp.beginPacket(NTP_SERVER, 123);
  udp.write(packetBuffer, NTP_PACKET_SIZE);
  udp.endPacket();
}

// Получение точного времени
time_t getNtpTime() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("NTP: Wi-Fi не подключен");
    return 0;
  }
  
  while (udp.parsePacket() > 0); // Очистка буфера
  
  Serial.println("NTP: Отправка запроса...");
  sendNTPpacket();
  
  // Ожидание ответа до 1500 мс
  unsigned long beginWait = millis();
  while (millis() - beginWait < 1500) {
    int size = udp.parsePacket();
    if (size >= NTP_PACKET_SIZE) {
      Serial.println("NTP: Пакет получен");
      udp.read(packetBuffer, NTP_PACKET_SIZE);
      
      unsigned long highWord = word(packetBuffer[40], packetBuffer[41]);
      unsigned long lowWord = word(packetBuffer[42], packetBuffer[43]);
      unsigned long secsSince1900 = highWord << 16 | lowWord;
      
      const unsigned long seventyYears = 2208988800UL;
      unsigned long epoch = secsSince1900 - seventyYears;
      
      // Применение часового пояса
      epoch += utcOffset * 3600;
      
      timeSynced = true;
      return epoch;
    }
    delay(10);
  }
  
  Serial.println("NTP: Таймаут");
  return 0;
}

// Обработчики веб-сервера
void handleRoot() {
  server.sendHeader("Content-Type", "text/html; charset=utf-8");
  String html = "<!DOCTYPE html><html><head><title>Clock Settings</title>";
  html += "<meta charset='UTF-8'>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
  html += "<style>";
  html += "body {font-family: Arial, sans-serif; margin: 20px; background: #f0f0f0;}";
  html += "button {padding: 10px; margin: 5px; border: none; border-radius: 4px; cursor: pointer;}";
  html += "input[type='range'] {width: 100px; vertical-align: middle;}";
  html += ".section {background: white; padding: 15px; margin: 10px 0; border-radius: 8px; box-shadow: 0 2px 5px rgba(0,0,0,0.1);}";
  html += "label {font-weight: bold; display: block; margin: 10px 0 5px;}";
  html += ".color-preview {display: inline-block; width: 20px; height: 20px; border-radius: 50%; vertical-align: middle; margin-left: 10px;}";
  html += "select {padding: 5px; margin: 5px 0;}";
  html += "</style></head><body>";
  html += "<h1>⏰ Часы</h1>";
  html += "<p>Текущий IP: <strong>" + localIP.toString() + "</strong></p>";
  
  if (now() > 0) {
    html += "<p>Текущее время: <strong>";
    if (hour() < 10) html += "0";
    html += String(hour()) + ":";
    if (minute() < 10) html += "0";
    html += String(minute()) + "</strong></p>";
  } else {
    html += "<p>Время: <strong>Не синхронизировано</strong></p>";
  }
  
  // Настройка яркости
  html += "<div class='section'>";
  html += "<label>💡 Яркость</label>";
  html += "<input type='range' min='0' max='255' value='" + String(brightness) + "' id='brightness'>";
  html += "<span id='brightnessValue'>" + String(brightness) + "</span>";
  html += "<button onclick='saveBrightness()' style='background: #007BFF; color: white;'>Сохранить</button>";
  html += "<div id='brightnessMsg'></div>";
  html += "</div>";
  
  // Настройка цвета
  html += "<div class='section'>";
  html += "<label>🎨 Цвет</label>";
  html += "<div>R <input type='range' min='0' max='255' value='" + String(red) + "' id='red' onchange='updateColor()'>";
  html += "<span id='redValue'>" + String(red) + "</span></div>";
  html += "<div>G <input type='range' min='0' max='255' value='" + String(green) + "' id='green' onchange='updateColor()'>";
  html += "<span id='greenValue'>" + String(green) + "</span></div>";
  html += "<div>B <input type='range' min='0' max='255' value='" + String(blue) + "' id='blue' onchange='updateColor()'>";
  html += "<span id='blueValue'>" + String(blue) + "</span></div>";
  html += "<div style='margin: 10px 0;'>Цвет: <div id='colorPreview' class='color-preview' style='background: rgb(" + String(red) + "," + String(green) + "," + String(blue) + ");'></div></div>";
  html += "<button onclick='saveColor()' style='background: #28a745; color: white;'>Сохранить цвет</button>";
  html += "<div id='colorMsg'></div>";
  html += "</div>";
  
  // Настройка часового пояса
  html += "<div class='section'>";
  html += "<label>🌍 Часовой пояс (UTC)</label>";
  html += "<select id='utcOffset'>";
  for (int i = -12; i <= 14; i++) {
    html += "<option value='" + String(i) + "'";
    if (i == utcOffset) html += " selected";
    html += ">UTC";
    if (i >= 0) html += "+";
    html += String(i) + "</option>";
  }
  html += "</select>";
  html += "<button onclick='saveUtcOffset()' style='background: #6f42c1; color: white;'>Сохранить пояс</button>";
  html += "<div id='utcMsg'></div>";
  html += "</div>";
  
  // Настройка Wi-Fi
  html += "<div class='section'>";
  html += "<label>📶 Wi-Fi</label>";
  html += "<p><a href='/wifi'><button style='background: #ffc107;'>Настроить сеть</button></a></p>";
  html += "</div>";
  
  html += "<script>";
  html += "function updateValue(id, valueId) { document.getElementById(valueId).innerText = document.getElementById(id).value; }";
  html += "function updateColor() {";
  html += "  let r = document.getElementById('red').value;";
  html += "  let g = document.getElementById('green').value;";
  html += "  let b = document.getElementById('blue').value;";
  html += "  document.getElementById('redValue').innerText = r;";
  html += "  document.getElementById('greenValue').innerText = g;";
  html += "  document.getElementById('blueValue').innerText = b;";
  html += "  document.getElementById('colorPreview').style.background = 'rgb(' + r + ',' + g + ',' + b + ')';";
  html += "}";
  html += "function saveBrightness() {";
  html += "  let v = document.getElementById('brightness').value;";
  html += "  fetch('/setbrightness?v=' + v)";
  html += "  .then(r => {";
  html += "    document.getElementById('brightnessValue').innerText = v;";
  html += "    document.getElementById('brightnessMsg').innerHTML = '<span style=\"color: green;\">✅ Сохранено</span>';";
  html += "    setTimeout(() => { document.getElementById('brightnessMsg').innerHTML = ''; }, 2000);";
  html += "  });";
  html += "}";
  html += "function saveColor() {";
  html += "  let r = document.getElementById('red').value;";
  html += "  let g = document.getElementById('green').value;";
  html += "  let b = document.getElementById('blue').value;";
  html += "  fetch('/setcolor?r=' + r + '&g=' + g + '&b=' + b)";
  html += "  .then(r => {";
  html += "    document.getElementById('colorMsg').innerHTML = '<span style=\"color: green;\">✅ Сохранено</span>';";
  html += "    setTimeout(() => { document.getElementById('colorMsg').innerHTML = ''; }, 2000);";
  html += "  });";
  html += "}";
  html += "function saveUtcOffset() {";
  html += "  let offset = document.getElementById('utcOffset').value;";
  html += "  fetch('/setutcoffset?offset=' + offset)";
  html += "  .then(r => {";
  html += "    document.getElementById('utcMsg').innerHTML = '<span style=\"color: green;\">✅ Сохранено</span>';";
  html += "    setTimeout(() => { document.getElementById('utcMsg').innerHTML = ''; }, 2000);";
  html += "  });";
  html += "}";
  html += "</script>";
  html += "</body></html>";
  server.send(200, "text/html", html);
}

void handleBrightness() {
  server.sendHeader("Content-Type", "text/html; charset=utf-8");
  String html = "<!DOCTYPE html><html><head><title>Яркость</title>";
  html += "<meta charset='UTF-8'>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1'></head><body>";
  html += "<h2>💡 Яркость: <span id='val'>" + String(brightness) + "</span></h2>";
  html += "<input type='range' min='0' max='255' value='" + String(brightness) + "'";
  html += " onchange='fetch(\"/setbrightness?v=\"+this.value)' style='width:100%'>";
  html += "<p><a href='/'><button>Назад</button></a></p>";
  html += "</body></html>";
  server.send(200, "text/html", html);
}

void handleSetBrightness() {
  if (server.hasArg("v")) {
    brightness = server.arg("v").toInt();
    if (brightness < 0) brightness = 0;
    if (brightness > 255) brightness = 255;
    strip.setBrightness(brightness);
    EEPROM.begin(512);
    EEPROM.write(BRIGHTNESS_ADDR, brightness);
    EEPROM.commit();
    EEPROM.end();
  }
  server.send(200, "text/plain", "ok");
}

void handleSetColor() {
  if (server.hasArg("r") && server.hasArg("g") && server.hasArg("b")) {
    red = server.arg("r").toInt();
    green = server.arg("g").toInt();
    blue = server.arg("b").toInt();
    // Ограничение значений
    if (red > 255) red = 255;
    if (green > 255) green = 255;
    if (blue > 255) blue = 255;
    saveColorSettings();
  }
  server.send(200, "text/plain", "ok");
}

void handleSetUtcOffset() {
  if (server.hasArg("offset")) {
    int offset = server.arg("offset").toInt();
    // Проверка диапазона (-12 до +14)
    if (offset >= -12 && offset <= 14) {
      utcOffset = offset;
      saveUtcOffset();
      // Перезапуск синхронизации времени
      timeSynced = false;
    }
  }
  server.send(200, "text/plain", "ok");
}

void handleWiFiSelect() {
  server.sendHeader("Content-Type", "text/html; charset=utf-8");
  if (WiFi.scanComplete() == -2) WiFi.scanNetworks(true);
  int n = WiFi.scanComplete();
  String html = "<!DOCTYPE html><html><head><title>Выбор Wi-Fi</title>";
  html += "<meta charset='UTF-8'>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1'></head><body>";
  html += "<h2>📶 Выберите сеть</h2><form action='/save-wifi' method='post'><select name='ssid'>";
  if (n == -2) html += "<option>Сканирование...</option>";
  else if (n == 0) html += "<option>Нет сетей</option>";
  else for (int i = 0; i < n; i++) html += "<option>" + WiFi.SSID(i) + "</option>";
  html += "</select><br><input type='password' name='pass' placeholder='Пароль'><br><button>Подключиться</button></form>";
  html += "<p><a href='/'><button>Назад</button></a></p>";
  html += "</body></html>";
  server.send(200, "text/html", html);
}

void handleSaveWiFi() {
  if (server.hasArg("ssid") && server.hasArg("pass")) {
    server.arg("ssid").toCharArray(savedSSID, MAX_SSID_LEN);
    server.arg("pass").toCharArray(savedPass, MAX_PASS_LEN);
    saveWiFiSettings();
    server.send(200, "text/html", "<h1>✅ Подключаемся...</h1>");
    delay(1000);
    ESP.restart();
  } else {
    server.send(200, "text/html", "<h2>❌ Ошибка</h2>");
  }
}

void setup() {
  Serial.begin(115200);
  strip.begin();
  
  // Загрузка настроек
  EEPROM.begin(512);
  brightness = EEPROM.read(BRIGHTNESS_ADDR);
  if (brightness == 0 || brightness > 255) brightness = BRIGHTNESS;
  EEPROM.end();
  
  strip.setBrightness(brightness);
  strip.show();
  
  // Загрузка цвета
  loadColorSettings();
  
  // Загрузка часового пояса
  loadUtcOffset();

  bool connected = false;

  // Подключение к Wi-Fi
  if (loadWiFiSettings()) {
    Serial.printf("🔐 Подключаемся к: %s\n", savedSSID);
    WiFi.mode(WIFI_STA);
    WiFi.begin(savedSSID, savedPass);
    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 8000) {
      delay(500);
      Serial.print(".");
    }
    if (WiFi.status() == WL_CONNECTED) {
      localIP = WiFi.localIP();
      Serial.println("\n✅ Подключено: " + localIP.toString());
      connected = true;
    }
  }

  // Подключение к известным сетям
  if (!connected) {
    WiFi.mode(WIFI_STA);
    for (int i = 0; i < NUM_KNOWN_SSIDS; i++) {
      WiFi.begin(KNOWN_SSIDS[i], COMMON_PASSWORD);
      unsigned long start = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - start < 6000) {
        delay(500);
      }
      if (WiFi.status() == WL_CONNECTED) {
        localIP = WiFi.localIP();
        connected = true;
        strcpy(savedSSID, KNOWN_SSIDS[i]);
        strcpy(savedPass, COMMON_PASSWORD);
        saveWiFiSettings();
        break;
      }
    }
  }

  // Точка доступа
  if (!connected) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);
    localIP = WiFi.softAPIP();
    shouldServeWiFi = true;
    Serial.println("🎉 Точка доступа: " + String(AP_SSID) + " IP: " + localIP.toString());
  }

  // Настройка веб-сервера
  server.on("/", HTTP_GET, handleRoot);
  server.on("/brightness", HTTP_GET, handleBrightness);
  server.on("/setbrightness", HTTP_GET, handleSetBrightness);
  server.on("/setcolor", HTTP_GET, handleSetColor);
  server.on("/setutcoffset", HTTP_GET, handleSetUtcOffset);
  server.on("/wifi", HTTP_GET, handleWiFiSelect);
  server.on("/save-wifi", HTTP_POST, handleSaveWiFi);
  server.begin();

  // Инициализация NTP
  udp.begin(localPort);
  Serial.println("NTP: UDP начат");
  
  // Установка поставщика времени
  setSyncProvider(getNtpTime);
  setSyncInterval(300); // Синхронизация каждые 5 минут

  Serial.println("\n⏰ Часы запущены!");
  Serial.println("🌐 http://" + localIP.toString());
}

void loop() {
  server.handleClient();

  // Периодическая проверка и синхронизация времени
  static unsigned long lastSyncAttempt = 0;
  if (WiFi.status() == WL_CONNECTED && !timeSynced && millis() - lastSyncAttempt > 5000) {
    time_t t = getNtpTime();
    if (t > 0) {
      setTime(t);
      timeSynced = true;
      Serial.println("Время синхронизировано");
    }
    lastSyncAttempt = millis();
  }

  // Обновление дисплея каждую секунду
  static unsigned long lastUpdate = 0;
  if (millis() - lastUpdate >= 1000) {
    // Мигание двоеточием (каждые 500 мс)
    static unsigned long lastColon = 0;
    if (millis() - lastColon >= 500) {
      colonVisible = !colonVisible;
      lastColon = millis();
    }
    
    displayTime();
    lastUpdate = millis();
  }
  
  delay(10);
}
