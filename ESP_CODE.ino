/*
  DUCO Miner - ESP32 (80MHz Power Saving Mode)
  Slower but cooler and uses less power
  really good btw!
*/

#define WIFI_SSID     "your_wifi"
#define WIFI_PASSWORD "your_pass"
#define DUCO_USERNAME "your_name"
#define RIG_NAME "MyMiner"
#define MINING_KEY ""

#pragma GCC optimize ("-Ofast")
#pragma GCC optimize ("-funroll-loops")

#ifdef ESP32    //if using you old esp32 
  #include <WiFi.h>
  #include <mbedtls/sha1.h>
  #define BOARD "ESP32"
  #define DUAL_CORE 1
#elif defined(ESP8266) // if using esp8266, should be more popular ig
  #include <ESP8266WiFi.h>
  #include <bearssl/bearssl.h>
  #define BOARD "ESP8266"
  #define DUAL_CORE 0
#endif

WiFiClient client;
String lastHash = "", targetHash = "";
int diff = 10;
bool gotJob = false, connected = false;
unsigned long totalHashes = 0, accepted = 0, rejected = 0;
float hashrate = 0;
unsigned long lastStat = 0, lastWifiCheck = 0;

#ifdef ESP32
  TaskHandle_t minerTask;
#endif

void numToStr(uint32_t num, char* out) {
  if (num == 0) { out[0] = '0'; out[1] = '\0'; return; }
  char temp[12];
  int i = 0;
  while (num > 0) {
    temp[i++] = '0' + (num % 10);
    num /= 10;
  }
  for (int j = 0; j < i; j++) out[j] = temp[i - 1 - j];
  out[i] = '\0';
}

void hashThis(const char* input, uint8_t* output) {
  #ifdef ESP32
    mbedtls_sha1_context ctx;
    mbedtls_sha1_init(&ctx);
    mbedtls_sha1_starts(&ctx);
    mbedtls_sha1_update(&ctx, (const uint8_t*)input, strlen(input));
    mbedtls_sha1_finish(&ctx, output);
    mbedtls_sha1_free(&ctx);
  #else
    br_sha1_context ctx;
    br_sha1_init(&ctx);
    br_sha1_update(&ctx, (const uint8_t*)input, strlen(input));
    br_sha1_out(&ctx, output);
  #endif
}

uint8_t hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return 0;
}

void hexToBytes(const char* hex, uint8_t* bytes, int len) {
  for (int i = 0; i < len; i++) {
    bytes[i] = (hexNibble(hex[i*2]) << 4) | hexNibble(hex[i*2+1]);
  }
}

void connectWiFi() {
  Serial.print("📡 WiFi: ");   
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 40) {
    delay(500);
    Serial.print(".");
    tries++;
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println(" OK!");
    Serial.print("   IP: "); Serial.println(WiFi.localIP());
    connected = true;
  } else {
    Serial.println(" Failed!");
    delay(2000);
    connectWiFi();
  }
}

void checkWiFi() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("\n⚠️ WiFi disconnected");
    connected = false;
    connectWiFi();
  } else {
    connected = true;
  }
}

bool getJob() {
  checkWiFi();
  if (!client.connect("server.duinocoin.com", 2811)) return false;
  
  client.print("JOB," + String(DUCO_USERNAME) + ",AVR," + String(MINING_KEY) + "\n");
  
  unsigned long start = millis();
  while (!client.available() && millis() - start < 10000) delay(10);
  
  if (client.available()) {
    String resp = client.readStringUntil('\n');
    resp.trim();
    
    int first = resp.indexOf(',');
    int second = resp.indexOf(',', first + 1);
    
    if (first > 0 && second > 0) {
      lastHash = resp.substring(0, first);
      targetHash = resp.substring(first + 1, second);
      diff = resp.substring(second + 1).toInt();
      if (diff < 1) diff = 10;
      
      Serial.println("\n⛏️ New job | Diff: " + String(diff));
      gotJob = true;
      client.stop();
      return true;
    }
  }
  client.stop();
  return false;
}

bool submitShare(uint32_t nonce) {
  checkWiFi();
  if (!client.connect("server.duinocoin.com", 2811)) return false;
  
  client.print(String(nonce) + ",0,ESP_Miner," + String(RIG_NAME) + "\n");
  
  unsigned long start = millis();
  while (!client.available() && millis() - start < 15000) delay(10);
  
  if (client.available()) {
    String resp = client.readStringUntil('\n');
    resp.trim();
    if (resp.startsWith("GOOD")) {
      accepted++;
      Serial.println("✅ Share accepted!");
      client.stop();
      return true;
    } else {
      rejected++;
      Serial.println("❌ Share rejected: " + resp);
      client.stop();
      return false;
    }
  }
  rejected++;
  client.stop();
  return false;
}

void doMining() {
  if (!gotJob) return;
  
  uint8_t targetBytes[20];
  hexToBytes(targetHash.c_str(), targetBytes, 20);
  
  uint32_t maxNonce = diff * 100;
  if (maxNonce < 1000) maxNonce = 1000;
  if (maxNonce > 500000) maxNonce = 500000;
  
  uint32_t nonce = 0;
  uint8_t result[20];
  char inputStr[80], nonceStr[12];
  unsigned long startTime = micros();
  unsigned long startHashes = totalHashes;
  
  while (nonce < maxNonce && gotJob) {
    numToStr(nonce, nonceStr);
    strcpy(inputStr, lastHash.c_str());
    strcat(inputStr, nonceStr);
    hashThis(inputStr, result);
    totalHashes++;
    
    if (memcmp(result, targetBytes, 20) == 0) {
      Serial.print("🔑 Found nonce: "); Serial.println(nonce);
      if (submitShare(nonce)) gotJob = false;
      return;
    }
    
    nonce++;
    
    if ((nonce & 0x1FFF) == 0) {
      unsigned long elapsed = micros() - startTime;
      if (elapsed > 0) {
        unsigned long done = totalHashes - startHashes;
        hashrate = (done * 1000000.0) / elapsed;
      }
      #ifdef ESP8266
        ESP.wdtFeed();
      #endif
    }
    
    if ((nonce & 0xFFF) == 0) yield();
  }
  
  gotJob = false;
  Serial.println("🔄 No nonce, new job...");
}

#ifdef ESP32
void minerTask(void* p) {
  Serial.println("🔥 Core 1 mining @ 80MHz");
  while (true) {
    if (gotJob && connected) doMining();
    else delay(10);
  }
}
#endif

void showStats() {
  unsigned long up = millis() / 1000;
  Serial.println("\n┌─────────────────────────────────────┐");
  Serial.print  ("│ Board: "); Serial.print(BOARD);
  for(int i=0; i<23-String(BOARD).length(); i++) Serial.print(" ");
  Serial.println("│");
  Serial.print  ("│ CPU: 80MHz | Hashrate: "); Serial.print(hashrate, 0); Serial.print(" H/s");
  for(int i=0; i<5-String(hashrate,0).length(); i++) Serial.print(" ");
  Serial.println("│");
  Serial.print  ("│ Shares: A/"); Serial.print(accepted); Serial.print(" R/"); Serial.println(rejected);
  Serial.print  ("│ Uptime: "); Serial.print(up/3600); Serial.print("h ");
  Serial.print((up%3600)/60); Serial.print("m "); Serial.print(up%60); Serial.print("s");
  for(int i=0; i<14; i++) Serial.print(" ");
  Serial.println("│");
  Serial.println("└─────────────────────────────────────┘");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  
  Serial.println("\n┌─────────────────────────────────────┐");
  Serial.println("│     DUCO Miner - 80MHz Mode         │");
  Serial.println("└─────────────────────────────────────┘"); //idk, unnecessary but lol
  
  #ifdef ESP32
    setCpuFrequencyMhz(80);  // <-- CHANGED TO 80MHz
    Serial.print("CPU: 80MHz (ESP32)");
  #else
    system_update_cpu_freq(160);
    Serial.print("CPU: 160MHz (ESP8266)");
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
  #endif
  Serial.println();
  
  connectWiFi();
  getJob();
  
  #ifdef ESP32
    xTaskCreatePinnedToCore(minerTask, "Miner", 8192, NULL, 3, &minerTask, 1);
    Serial.println("Dual-core: ON");
  #endif
  
  Serial.println("\n⛏️ Mining at reduced speed...\n");
  lastStat = millis();
}

void loop() {
  unsigned long now = millis();
  
  if (now - lastStat >= 10000) {
    showStats();
    lastStat = now;
  }
  
  if (now - lastWifiCheck >= 5000) {
    checkWiFi();
    lastWifiCheck = now;   //checking wifi, so no more problems and no shares woould go down the drain!
  }
  
  #ifndef ESP32
    if (gotJob && connected) doMining();
    else if (!gotJob) { getJob(); delay(100); }
  #else
    if (!gotJob && connected) { getJob(); delay(100); }
  #endif
  
  if (!connected) {
    delay(5000);
    connectWiFi();
  }
  
  delay(10);
}
