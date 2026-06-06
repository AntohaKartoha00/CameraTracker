#include <Arduino.h>
#include "esp_camera.h"
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ESP32Servo.h>


#include "board_config.h"
#include "camera_index.h"

Preferences preferences;
WebServer setupServer(80);

String savedSsid;
String savedPassword;

bool wifiSetupDone = false;
IPAddress cameraIp;

const char *setupApSsid = "ESP32-Camera-Setup";
const char *defaultSetupApPassword = "12345678";
String setupApPassword = defaultSetupApPassword;

void loadSetupApPassword() {
  preferences.begin("wifi", true);
  setupApPassword = preferences.getString("ap_password", defaultSetupApPassword);
  preferences.end();

  setupApPassword.trim();

    if (setupApPassword.length() < 8 || setupApPassword.length() > 63) {
    setupApPassword = defaultSetupApPassword;
  }
}


static void sendSetupGzipHtml(int statusCode, const unsigned char *page, size_t pageLen) {
  setupServer.sendHeader("Content-Encoding", "gzip");
  setupServer.sendHeader("Cache-Control", "no-store");
  setupServer.send_P(statusCode, "text/html; charset=utf-8", (const char *)page, pageLen);
}

static void sendWifiConnectedPage(const String &cameraUrl) {
  size_t contentLength =
    wifi_connected_html_part1_len +
    cameraUrl.length() +
    wifi_connected_html_part2_len +
    cameraUrl.length() +
    wifi_connected_html_part3_len;

  setupServer.setContentLength(contentLength);
  setupServer.send(200, "text/html; charset=utf-8", "");

  WiFiClient client = setupServer.client();
  client.write(wifi_connected_html_part1, wifi_connected_html_part1_len);
  client.print(cameraUrl);
  client.write(wifi_connected_html_part2, wifi_connected_html_part2_len);
  client.print(cameraUrl);
  client.write(wifi_connected_html_part3, wifi_connected_html_part3_len);
}


void startWifiSetupPortal() {
  Serial.println("Starting Wi-Fi setup portal...");

  WiFi.disconnect(false);
  delay(500);

  WiFi.mode(WIFI_AP);
  delay(500);

  loadSetupApPassword();

  bool apStarted = WiFi.softAP(setupApSsid, setupApPassword.c_str());

  Serial.print("AP started: ");
  Serial.println(apStarted ? "YES" : "NO");

  Serial.print("Setup AP SSID: ");
  Serial.println(setupApSsid);

  Serial.println("Setup AP password: [hidden]");

  Serial.print("Setup page: http://");
  Serial.println(WiFi.softAPIP());

  setupServer.on("/", HTTP_GET, []() {
    Serial.println("GET /");
    sendSetupGzipHtml(200, wifi_setup_html_gz, wifi_setup_html_gz_len);
  });

  setupServer.on("/save", HTTP_ANY, []() {
    Serial.println("SAVE HANDLER CALLED");

    String newSsid = setupServer.arg("ssid");
    String newPassword = setupServer.arg("password");

    newSsid.trim();
    newPassword.trim();

    if (newSsid.length() == 0) {
      sendSetupGzipHtml(400, wifi_empty_ssid_html_gz, wifi_empty_ssid_html_gz_len);
      return;
    }

    preferences.begin("wifi", false);
    preferences.putString("ssid", newSsid);
    preferences.putString("password", newPassword);
    preferences.end();

    Serial.println("Wi-Fi credentials saved");
    Serial.print("Saved SSID: ");
    Serial.println(newSsid);

    WiFi.mode(WIFI_AP_STA);
    WiFi.begin(newSsid.c_str(), newPassword.c_str());
    WiFi.setSleep(false);

    Serial.print("Connecting to Wi-Fi");

    unsigned long startAttemptTime = millis();

    while (WiFi.status() != WL_CONNECTED && millis() - startAttemptTime < 15000) {
      delay(500);
      Serial.print(".");
    }

    Serial.println();

    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("Wi-Fi connection failed");

      sendSetupGzipHtml(200, wifi_connect_error_html_gz, wifi_connect_error_html_gz_len);

      return;
    }

    cameraIp = WiFi.localIP();

    Serial.println("Wi-Fi connected");
    Serial.print("Camera IP: ");
    Serial.println(cameraIp);

    String cameraUrl = "http://" + cameraIp.toString();

    sendWifiConnectedPage(cameraUrl);

    wifiSetupDone = true;
  });

  setupServer.onNotFound([]() {
    Serial.print("Not found: ");
    Serial.println(setupServer.uri());

    setupServer.send(
      404,
      "text/plain; charset=utf-8",
      "404 Not Found: " + setupServer.uri()
    );
  });

  setupServer.begin();
  Serial.println("Setup web server started");

  while (!wifiSetupDone) {
    setupServer.handleClient();
    delay(5);
  }
  unsigned long waitAfterSave = millis();
  while (millis() - waitAfterSave < 3000) {
    setupServer.handleClient();
    delay(5);
  }
  setupServer.stop();
  Serial.println("Setup portal stopped");
}

bool loadWifiCredentials() {
  preferences.begin("wifi", true);

  savedSsid = preferences.getString("ssid", "");
  savedPassword = preferences.getString("password", "");

  preferences.end();

  return savedSsid.length() > 0;
}

bool connectToSavedWifi() {
  if (!loadWifiCredentials()) {
    Serial.println("No saved Wi-Fi credentials");
    return false;
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(savedSsid.c_str(), savedPassword.c_str());
  WiFi.setSleep(false);

  Serial.print("Connecting to Wi-Fi: ");
  Serial.println(savedSsid);

  unsigned long startAttemptTime = millis();

  while (WiFi.status() != WL_CONNECTED && millis() - startAttemptTime < 15000) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("Wi-Fi connected");
    Serial.print("IP address: ");
    Serial.println(WiFi.localIP());
    return true;
  }

  Serial.println("Wi-Fi connection failed");
  return false;
}



Servo panServo;   
Servo tiltServo; 

const int servoPin = 13;
const int tiltServoPin = 12;

// Поточні кути сервоприводів
int currentPanAngle = 90;
int currentTiltAngle = 90;

// Цільові кути сервоприводів
int targetPanAngle = 90;
int targetTiltAngle = 90;

// Плавні дробові позиції
float smoothPanAngle = 90.0;
float smoothTiltAngle = 90.0;

// Налаштування плавності
const unsigned long SERVO_UPDATE_INTERVAL_MS = 30; 
const float SERVO_STEP = 0.35; 

unsigned long lastServoUpdateMs = 0;

// ===========================
// Function declarations
// ===========================
void startCameraServer();
void setupLedFlash();

// Безпечне обмеження кута
int clampServoAngle(int angle) {
  if (angle < 0) return 0;
  if (angle > 180) return 180;
  return angle;
}

float moveToward(float current, float target, float step) {
  if (abs(target - current) <= step) {
    return target;
  }

  if (target > current) {
    return current + step;
  } else {
    return current - step;
  }
}

void writePanNow(int angle) {
  currentPanAngle = clampServoAngle(angle);
  targetPanAngle = currentPanAngle;
  smoothPanAngle = currentPanAngle;
  panServo.write(currentPanAngle);
}

void writeTiltNow(int angle) {
  currentTiltAngle = clampServoAngle(angle);
  targetTiltAngle = currentTiltAngle;
  smoothTiltAngle = currentTiltAngle;
  tiltServo.write(currentTiltAngle);
}


void setPanAngle(int angle) {
  targetPanAngle = clampServoAngle(angle);
}


void setTiltAngle(int angle) {
  targetTiltAngle = clampServoAngle(angle);
}


void setCameraAngles(int pan, int tilt) {
  setPanAngle(pan);
  setTiltAngle(tilt);
}


void setCameraAnglesNow(int pan, int tilt) {
  writePanNow(pan);
  writeTiltNow(tilt);
}
void stopServosAtCurrentPosition() {
  targetPanAngle = currentPanAngle;
  targetTiltAngle = currentTiltAngle;

  smoothPanAngle = currentPanAngle;
  smoothTiltAngle = currentTiltAngle;

  panServo.write(currentPanAngle);
  tiltServo.write(currentTiltAngle);
}


void updateSmoothServos() {
  unsigned long now = millis();

  if (now - lastServoUpdateMs < SERVO_UPDATE_INTERVAL_MS) {
    return;
  }

  lastServoUpdateMs = now;

  smoothPanAngle = moveToward(smoothPanAngle, targetPanAngle, SERVO_STEP);
  smoothTiltAngle = moveToward(smoothTiltAngle, targetTiltAngle, SERVO_STEP);

  int newPanAngle = round(smoothPanAngle);
  int newTiltAngle = round(smoothTiltAngle);

  if (newPanAngle != currentPanAngle) {
    currentPanAngle = newPanAngle;
    panServo.write(currentPanAngle);
  }

  if (newTiltAngle != currentTiltAngle) {
    currentTiltAngle = newTiltAngle;
    tiltServo.write(currentTiltAngle);
  }
}

void setup() {
  Serial.begin(115200);
  Serial.setDebugOutput(false);
  Serial.println();

  ESP32PWM::allocateTimer(2);

  panServo.setPeriodHertz(50);
  panServo.attach(servoPin, 500, 2400);
  writePanNow(90);

  tiltServo.setPeriodHertz(50);
  tiltServo.attach(tiltServoPin, 500, 2400);
  writeTiltNow(90);

  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.frame_size = FRAMESIZE_VGA;
  config.pixel_format = PIXFORMAT_JPEG;
  config.grab_mode = CAMERA_GRAB_LATEST;
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.jpeg_quality = 14;
  config.fb_count = 3;

  if (config.pixel_format == PIXFORMAT_JPEG) {
  if (psramFound()) {
    config.frame_size = FRAMESIZE_QVGA;
    config.jpeg_quality = 14;
    config.fb_count = 2;
    config.fb_location = CAMERA_FB_IN_PSRAM;
    config.grab_mode = CAMERA_GRAB_LATEST;
  } else {
    config.frame_size = FRAMESIZE_QVGA;
    config.jpeg_quality = 14;
    config.fb_count = 1;
    config.fb_location = CAMERA_FB_IN_DRAM;
    config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
  }
} else {
    config.frame_size = FRAMESIZE_240X240;

#if CONFIG_IDF_TARGET_ESP32S3
    config.fb_count = 2;
#endif
  }

#if defined(CAMERA_MODEL_ESP_EYE)
  pinMode(13, INPUT_PULLUP);
  pinMode(14, INPUT_PULLUP);
#endif

  
  if (!connectToSavedWifi()) {
    startWifiSetupPortal();
  }

 
  esp_err_t err = esp_camera_init(&config);

  if (err != ESP_OK) {
    Serial.printf("Camera init failed with error 0x%x\n", err);
    Serial.println("Wi-Fi is running, but camera failed to start.");

   
  } else {
    sensor_t *s = esp_camera_sensor_get();

    if (s->id.PID == OV3660_PID) {
      s->set_vflip(s, 1);
      s->set_brightness(s, 1);
      s->set_saturation(s, -2);
    }


      if (config.pixel_format == PIXFORMAT_JPEG) {
      s->set_framesize(s, FRAMESIZE_QVGA);
      s->set_quality(s, 14);
    }

#if defined(CAMERA_MODEL_M5STACK_WIDE) || defined(CAMERA_MODEL_M5STACK_ESP32CAM)
    s->set_vflip(s, 1);
    s->set_hmirror(s, 1);
#endif

#if defined(CAMERA_MODEL_ESP32S3_EYE)
    s->set_vflip(s, 1);
#endif
  }

#if defined(LED_GPIO_NUM)
  setupLedFlash();
#endif

  startCameraServer();

  Serial.print("Camera Ready! Use 'http://");
  Serial.print(WiFi.localIP());
  Serial.println("' to connect");
}

void loop() {
  updateSmoothServos();

  static unsigned long lastWifiCheckMs = 0;
  static unsigned long wifiLostSinceMs = 0;

  unsigned long now = millis();

  if (now - lastWifiCheckMs >= 3000) {
    lastWifiCheckMs = now;

    if (savedSsid.length() > 0 && WiFi.status() != WL_CONNECTED) {
      if (wifiLostSinceMs == 0) {
        wifiLostSinceMs = now;
        Serial.println("Wi-Fi lost");
      }

      Serial.println("Trying Wi-Fi reconnect...");

      WiFi.disconnect(false);
      delay(100);
      WiFi.begin(savedSsid.c_str(), savedPassword.c_str());

      if (now - wifiLostSinceMs > 15000) {
        Serial.println("Wi-Fi did not recover. Restarting ESP32...");
        delay(500);
        ESP.restart();
      }
    } else {
      wifiLostSinceMs = 0;
    }
  }

  delay(5);
}


