
#include "Arduino.h"
  #include <Preferences.h>
  #include "esp_http_server.h"
  #include "esp_timer.h"
  #include "esp_camera.h"
  #include "img_converters.h"
  #include "fb_gfx.h"
  #include "esp32-hal-ledc.h"
  #include "sdkconfig.h"
  #include "camera_index.h"
  #include "board_config.h"
  #include "ESP32Servo.h"
  Preferences wifiPreferences;

  
  const char *DEFAULT_PANEL_PASSWORD = "12345678";


  const char *AUTH_COOKIE_NAME = "esp32_auth";
  const char *AUTH_COOKIE_VALUE = "ESP32_CAMERA_SESSION_2026_CHANGE_ME";

  const char *CAMERA_API_KEY = "ESP32_CAMERA_API_2026_CHANGE_ME";

  String urlDecode(const char *text);

  String loadPanelPassword() {
    Preferences securityPrefs;
    securityPrefs.begin("security", true);

    String password = securityPrefs.getString("panel_password", DEFAULT_PANEL_PASSWORD);

    securityPrefs.end();

    password.trim();

    if (password.length() < 4 || password.length() > 63) {
      password = DEFAULT_PANEL_PASSWORD;
    }

    return password;
  }

  static esp_err_t sendLoginPage(httpd_req_t *req, bool wrongPassword = false) {
    const unsigned char *page = wrongPassword ? login_wrong_html_gz : login_html_gz;
    const size_t pageLen = wrongPassword ? login_wrong_html_gz_len : login_html_gz_len;

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    return httpd_resp_send(req, (const char *)page, pageLen);
  }

  static bool hasValidAuthCookie(httpd_req_t *req) {
    size_t cookieLen = httpd_req_get_hdr_value_len(req, "Cookie");

    if (cookieLen == 0) {
      return false;
    }

    char *cookie = (char *)malloc(cookieLen + 1);

    if (!cookie) {
      return false;
    }

    bool ok = false;

    if (httpd_req_get_hdr_value_str(req, "Cookie", cookie, cookieLen + 1) == ESP_OK) {
      String expected = String(AUTH_COOKIE_NAME) + "=" + AUTH_COOKIE_VALUE;

      if (strstr(cookie, expected.c_str()) != NULL) {
        ok = true;
      }
    }

    free(cookie);

    return ok;
  }

  static bool hasValidApiKey(httpd_req_t *req) {
    size_t queryLen = httpd_req_get_url_query_len(req) + 1;

    if (queryLen <= 1) {
      return false;
    }

    char *query = (char *)malloc(queryLen);

    if (!query) {
      return false;
    }

    char key[96] = {0};
    bool ok = false;

    if (
      httpd_req_get_url_query_str(req, query, queryLen) == ESP_OK &&
      httpd_query_key_value(query, "key", key, sizeof(key)) == ESP_OK
    ) {
      if (strcmp(key, CAMERA_API_KEY) == 0) {
        ok = true;
      }
    }

    free(query);

    return ok;
  }

  static bool isAuthorized(httpd_req_t *req) {
    if (hasValidAuthCookie(req)) {
      return true;
    }

    if (hasValidApiKey(req)) {
      return true;
    }

    return false;
  }

  typedef esp_err_t (*camera_route_handler_t)(httpd_req_t *req);

typedef struct {
  camera_route_handler_t handler;
} protected_handler_t;

static esp_err_t auth_wrapper(httpd_req_t *req) {
  if (!isAuthorized(req)) {
    httpd_resp_set_status(req, "401 Unauthorized");
    return sendLoginPage(req, false);
  }

  protected_handler_t *protectedHandler = (protected_handler_t *)req->user_ctx;

  if (!protectedHandler || !protectedHandler->handler) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }

  return protectedHandler->handler(req);
}

  static bool requireAuth(httpd_req_t *req) {
    if (isAuthorized(req)) {
      return true;
    }

    httpd_resp_set_status(req, "401 Unauthorized");
    sendLoginPage(req, false);

    return false;
  }

  #define REQUIRE_AUTH() do { if (!requireAuth(req)) return ESP_OK; } while (0)

  static esp_err_t login_handler(httpd_req_t *req) {
    if (req->method == HTTP_GET) {
      return sendLoginPage(req, false);
    }

    if (req->content_len <= 0 || req->content_len > 160) {
      return sendLoginPage(req, true);
    }

    char body[180] = {0};
    int totalReceived = 0;
    int remaining = req->content_len;

    while (remaining > 0 && totalReceived < (int)sizeof(body) - 1) {
      int canRead = remaining;

      if (canRead > (int)sizeof(body) - 1 - totalReceived) {
        canRead = (int)sizeof(body) - 1 - totalReceived;
      }

      int received = httpd_req_recv(
        req,
        body + totalReceived,
        canRead
      );

      if (received <= 0) {
        return sendLoginPage(req, true);
      }

      totalReceived += received;
      remaining -= received;
    }

    body[totalReceived] = '\0';

    char passwordEncoded[96] = {0};

    if (httpd_query_key_value(body, "password", passwordEncoded, sizeof(passwordEncoded)) != ESP_OK) {
      return sendLoginPage(req, true);
    }

    String submittedPassword = urlDecode(passwordEncoded);
    submittedPassword.trim();

    String realPassword = loadPanelPassword();

    if (submittedPassword != realPassword) {
      Serial.println("Panel login failed");
      return sendLoginPage(req, true);
    }

    Serial.println("Panel login successful");

    String cookie =
      String(AUTH_COOKIE_NAME) + "=" + AUTH_COOKIE_VALUE +
      "; Path=/; Max-Age=86400; SameSite=Lax";

    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_set_hdr(req, "Set-Cookie", cookie.c_str());
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    return httpd_resp_send(req, "", 0);
  }

  static esp_err_t logout_handler(httpd_req_t *req) {
    String cookie =
      String(AUTH_COOKIE_NAME) + "=deleted; Path=/; Max-Age=0; SameSite=Lax";

    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/login");
    httpd_resp_set_hdr(req, "Set-Cookie", cookie.c_str());
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    return httpd_resp_send(req, "", 0);
  }

  #if defined(ARDUINO_ARCH_ESP32) && defined(CONFIG_ARDUHAL_ESP_LOG)
  #include "esp32-hal-log.h"
  #endif

  // LED FLASH setup
  #if defined(LED_GPIO_NUM)
  #define CONFIG_LED_MAX_INTENSITY 255

  int led_duty = 0;
  bool isStreaming = false;

  #endif

  typedef struct {
    httpd_req_t *req;
    size_t len;
  } jpg_chunking_t;

  #define PART_BOUNDARY "123456789000000000000987654321"
  static const char *_STREAM_CONTENT_TYPE = "multipart/x-mixed-replace;boundary=" PART_BOUNDARY;
  static const char *_STREAM_BOUNDARY = "\r\n--" PART_BOUNDARY "\r\n";
  static const char *_STREAM_PART = "Content-Type: image/jpeg\r\nContent-Length: %u\r\nX-Timestamp: %d.%06d\r\n\r\n";

  httpd_handle_t stream_httpd = NULL;
  httpd_handle_t camera_httpd = NULL;

  volatile int cameraFailCount = 0;
  unsigned long lastCameraFailMs = 0;

  const int CAMERA_FAIL_RESTART_COUNT = 6;
  const unsigned long CAMERA_FAIL_WINDOW_MS = 10000;

  void markCameraOk() {
    cameraFailCount = 0;
    lastCameraFailMs = 0;
  }

  void markCameraFail(const char *source) {
    unsigned long now = millis();

    if (lastCameraFailMs == 0 || now - lastCameraFailMs > CAMERA_FAIL_WINDOW_MS) {
      cameraFailCount = 1;
    } else {
      cameraFailCount++;
    }

    lastCameraFailMs = now;

    Serial.print("Camera frame fail from ");
    Serial.print(source);
    Serial.print(" | count=");
    Serial.println(cameraFailCount);

    if (cameraFailCount >= CAMERA_FAIL_RESTART_COUNT) {
      Serial.println("Camera is unstable. Restarting ESP32...");
      delay(300);
      ESP.restart();
    }
  }
  volatile bool streamStopRequested = false;
  volatile bool cameraSettingsBusy = false;

  typedef struct {
    size_t size;   //number of values used for filtering
    size_t index;  //current value index
    size_t count;  //value count
    int sum;
    int *values;  //array to be filled with values
  } ra_filter_t;

  static ra_filter_t ra_filter;

  static ra_filter_t *ra_filter_init(ra_filter_t *filter, size_t sample_size) {
    memset(filter, 0, sizeof(ra_filter_t));

    filter->values = (int *)malloc(sample_size * sizeof(int));
    if (!filter->values) {
      return NULL;
    }
    memset(filter->values, 0, sample_size * sizeof(int));

    filter->size = sample_size;
    return filter;
  }

  #if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_INFO
  static int ra_filter_run(ra_filter_t *filter, int value) {
    if (!filter->values) {
      return value;
    }
    filter->sum -= filter->values[filter->index];
    filter->values[filter->index] = value;
    filter->sum += filter->values[filter->index];
    filter->index++;
    filter->index = filter->index % filter->size;
    if (filter->count < filter->size) {
      filter->count++;
    }
    return filter->sum / filter->count;
  }
  #endif

  #if defined(LED_GPIO_NUM)
  void enable_led(bool en) {  // Turn LED On or Off
    int duty = en ? led_duty : 0;
    if (en && isStreaming && (led_duty > CONFIG_LED_MAX_INTENSITY)) {
      duty = CONFIG_LED_MAX_INTENSITY;
    }
    ledcWrite(LED_GPIO_NUM, duty);
    log_i("Set LED intensity to %d", duty);
  }
  #endif

  static esp_err_t bmp_handler(httpd_req_t *req) {
    camera_fb_t *fb = NULL;
    esp_err_t res = ESP_OK;
  #if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_INFO
    int64_t fr_start = esp_timer_get_time();
  #endif
    fb = esp_camera_fb_get();
    if (!fb) {
      log_e("Camera capture failed");
      httpd_resp_send_500(req);
      return ESP_FAIL;
    }

    httpd_resp_set_type(req, "image/x-windows-bmp");
    httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=capture.bmp");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    char ts[32];
    snprintf(ts, 32, "%" PRIu32 ".%06" PRIu32, (uint32_t)fb->timestamp.tv_sec, (uint32_t)fb->timestamp.tv_usec);
    httpd_resp_set_hdr(req, "X-Timestamp", (const char *)ts);

    uint8_t *buf = NULL;
    size_t buf_len = 0;
    bool converted = frame2bmp(fb, &buf, &buf_len);
    esp_camera_fb_return(fb);
    if (!converted) {
      log_e("BMP Conversion failed");
      httpd_resp_send_500(req);
      return ESP_FAIL;
    }
    res = httpd_resp_send(req, (const char *)buf, buf_len);
    free(buf);
  #if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_INFO
    int64_t fr_end = esp_timer_get_time();
  #endif
    log_i("BMP: %" PRId32 "ms, %" PRIu32 "B", (int32_t)((fr_end - fr_start) / 1000), (uint32_t)buf_len);
    return res;
  }

  static size_t jpg_encode_stream(void *arg, size_t index, const void *data, size_t len) {
    jpg_chunking_t *j = (jpg_chunking_t *)arg;
    if (!index) {
      j->len = 0;
    }
    if (httpd_resp_send_chunk(j->req, (const char *)data, len) != ESP_OK) {
      return 0;
    }
    j->len += len;
    return len;
  }

  static esp_err_t capture_handler(httpd_req_t *req) {
    camera_fb_t *fb = NULL;
    esp_err_t res = ESP_OK;

  #if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_INFO
    int64_t fr_start = esp_timer_get_time();
  #endif

    fb = esp_camera_fb_get();

    if (!fb) {
      log_e("Camera capture failed");
      markCameraFail("capture");

      httpd_resp_set_type(req, "text/plain; charset=utf-8");
      httpd_resp_set_status(req, "503 Service Unavailable");
      return httpd_resp_send(req, "Camera capture failed", HTTPD_RESP_USE_STRLEN);
    }

    markCameraOk();

    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=capture.jpg");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    char ts[32];
    snprintf(
      ts,
      sizeof(ts),
      "%" PRIu32 ".%06" PRIu32,
      (uint32_t)fb->timestamp.tv_sec,
      (uint32_t)fb->timestamp.tv_usec
    );

    httpd_resp_set_hdr(req, "X-Timestamp", (const char *)ts);

  #if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_INFO
    size_t fb_len = 0;
  #endif

    if (fb->format == PIXFORMAT_JPEG) {
  #if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_INFO
      fb_len = fb->len;
  #endif
      res = httpd_resp_send(req, (const char *)fb->buf, fb->len);
    } else {
      jpg_chunking_t jchunk = {req, 0};
      res = frame2jpg_cb(fb, 80, jpg_encode_stream, &jchunk) ? ESP_OK : ESP_FAIL;
      httpd_resp_send_chunk(req, NULL, 0);

  #if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_INFO
      fb_len = jchunk.len;
  #endif
    }

    esp_camera_fb_return(fb);

  #if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_INFO
    int64_t fr_end = esp_timer_get_time();
    log_i(
      "JPG: %" PRIu32 "B %" PRId32 " ms",
      (uint32_t)fb_len,
      (int32_t)((fr_end - fr_start) / 1000)
    );
  #endif

    return res;
  }

  static esp_err_t stream_handler(httpd_req_t *req) {
    camera_fb_t *fb = NULL;
    struct timeval _timestamp;
    esp_err_t res = ESP_OK;
    size_t _jpg_buf_len = 0;
    uint8_t *_jpg_buf = NULL;
    char part_buf[128];

    int streamLocalFailCount = 0;

    static int64_t last_frame = 0;

    if (!last_frame) {
      last_frame = esp_timer_get_time();
    }

    res = httpd_resp_set_type(req, _STREAM_CONTENT_TYPE);

    if (res != ESP_OK) {
      return res;
    }

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "X-Framerate", "15");

  #if defined(LED_GPIO_NUM)
    isStreaming = true;
    enable_led(true);
  #endif

    while (true) {
      if (streamStopRequested || cameraSettingsBusy) {
        res = ESP_FAIL;
        break;
      }

      fb = esp_camera_fb_get();

      if (!fb) {
        log_e("Camera capture failed in stream");

        streamLocalFailCount++;
        markCameraFail("stream");

        if (streamLocalFailCount >= 3) {
          Serial.println("Stream failed several times. Closing stream connection.");
          res = ESP_FAIL;
          break;
        }

        vTaskDelay(100 / portTICK_PERIOD_MS);
        continue;
      }

      streamLocalFailCount = 0;
      markCameraOk();

      _timestamp.tv_sec = fb->timestamp.tv_sec;
      _timestamp.tv_usec = fb->timestamp.tv_usec;

      if (fb->format != PIXFORMAT_JPEG) {
        bool jpeg_converted = frame2jpg(fb, 80, &_jpg_buf, &_jpg_buf_len);

        esp_camera_fb_return(fb);
        fb = NULL;

        if (!jpeg_converted) {
          log_e("JPEG compression failed");
          markCameraFail("stream-jpeg");
          res = ESP_FAIL;
          break;
        }
      } else {
        _jpg_buf_len = fb->len;
        _jpg_buf = fb->buf;
      }

      if (res == ESP_OK) {
        res = httpd_resp_send_chunk(req, _STREAM_BOUNDARY, strlen(_STREAM_BOUNDARY));
      }

      if (res == ESP_OK) {
        size_t hlen = snprintf(
          (char *)part_buf,
          sizeof(part_buf),
          _STREAM_PART,
          _jpg_buf_len,
          _timestamp.tv_sec,
          _timestamp.tv_usec
        );

        res = httpd_resp_send_chunk(req, (const char *)part_buf, hlen);
      }

      if (res == ESP_OK) {
        res = httpd_resp_send_chunk(req, (const char *)_jpg_buf, _jpg_buf_len);
      }

      if (fb) {
        esp_camera_fb_return(fb);
        fb = NULL;
        _jpg_buf = NULL;
      } else if (_jpg_buf) {
        free(_jpg_buf);
        _jpg_buf = NULL;
      }

      if (res != ESP_OK) {
        log_e("Send frame failed");
        break;
      }

      int64_t fr_end = esp_timer_get_time();
      int64_t frame_time = fr_end - last_frame;

      last_frame = fr_end;
      frame_time /= 1000;

  #if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_INFO
      uint32_t avg_frame_time = ra_filter_run(&ra_filter, frame_time);
  #endif

      const int target_frame_time_ms = 80;

      if (frame_time < target_frame_time_ms) {
        vTaskDelay((target_frame_time_ms - frame_time) / portTICK_PERIOD_MS);
      }
    }

  #if defined(LED_GPIO_NUM)
    isStreaming = false;
    enable_led(false);
  #endif

    return res;
  }

  static esp_err_t parse_get(httpd_req_t *req, char **obuf) {
    char *buf = NULL;
    size_t buf_len = 0;

    buf_len = httpd_req_get_url_query_len(req) + 1;
    if (buf_len > 1) {
      buf = (char *)malloc(buf_len);
      if (!buf) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
      }
      if (httpd_req_get_url_query_str(req, buf, buf_len) == ESP_OK) {
        *obuf = buf;
        return ESP_OK;
      }
      free(buf);
    }
    httpd_resp_send_404(req);
    return ESP_FAIL;
  }

  static esp_err_t cmd_handler(httpd_req_t *req) {
    char *buf = NULL;
    char variable[32];
    char value[32];

    if (parse_get(req, &buf) != ESP_OK) {
      return ESP_FAIL;
    }
    if (httpd_query_key_value(buf, "var", variable, sizeof(variable)) != ESP_OK || httpd_query_key_value(buf, "val", value, sizeof(value)) != ESP_OK) {
      free(buf);
      httpd_resp_send_404(req);
      return ESP_FAIL;
    }
    free(buf);

    int val = atoi(value);
    log_i("%s = %d", variable, val);
    sensor_t *s = esp_camera_sensor_get();
    int res = 0;

    if (!strcmp(variable, "framesize")) {
      if (s->pixformat == PIXFORMAT_JPEG) {
        res = s->set_framesize(s, (framesize_t)val);
      }
    } else if (!strcmp(variable, "quality")) {
      res = s->set_quality(s, val);
    } else if (!strcmp(variable, "contrast")) {
      res = s->set_contrast(s, val);
    } else if (!strcmp(variable, "brightness")) {
      res = s->set_brightness(s, val);
    } else if (!strcmp(variable, "saturation")) {
      res = s->set_saturation(s, val);
    } else if (!strcmp(variable, "gainceiling")) {
      res = s->set_gainceiling(s, (gainceiling_t)val);
    } else if (!strcmp(variable, "colorbar")) {
      res = s->set_colorbar(s, val);
    } else if (!strcmp(variable, "awb")) {
      res = s->set_whitebal(s, val);
    } else if (!strcmp(variable, "agc")) {
      res = s->set_gain_ctrl(s, val);
    } else if (!strcmp(variable, "aec")) {
      res = s->set_exposure_ctrl(s, val);
    } else if (!strcmp(variable, "hmirror")) {
      res = s->set_hmirror(s, val);
    } else if (!strcmp(variable, "vflip")) {
      res = s->set_vflip(s, val);
    } else if (!strcmp(variable, "awb_gain")) {
      res = s->set_awb_gain(s, val);
    } else if (!strcmp(variable, "agc_gain")) {
      res = s->set_agc_gain(s, val);
    } else if (!strcmp(variable, "aec_value")) {
      res = s->set_aec_value(s, val);
    } else if (!strcmp(variable, "aec2")) {
      res = s->set_aec2(s, val);
    } else if (!strcmp(variable, "dcw")) {
      res = s->set_dcw(s, val);
    } else if (!strcmp(variable, "bpc")) {
      res = s->set_bpc(s, val);
    } else if (!strcmp(variable, "wpc")) {
      res = s->set_wpc(s, val);
    } else if (!strcmp(variable, "raw_gma")) {
      res = s->set_raw_gma(s, val);
    } else if (!strcmp(variable, "lenc")) {
      res = s->set_lenc(s, val);
    } else if (!strcmp(variable, "special_effect")) {
      res = s->set_special_effect(s, val);
    } else if (!strcmp(variable, "wb_mode")) {
      res = s->set_wb_mode(s, val);
    } else if (!strcmp(variable, "ae_level")) {
      res = s->set_ae_level(s, val);
    }
  #if defined(LED_GPIO_NUM)
    else if (!strcmp(variable, "led_intensity")) {
      led_duty = val;
      if (isStreaming) {
        enable_led(true);
      }
    }
  #endif
    else {
      log_i("Unknown command: %s", variable);
      res = -1;
    }

    if (res < 0) {
      return httpd_resp_send_500(req);
    }

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
  }


  static esp_err_t safe_framesize_handler(httpd_req_t *req) {
    char *buf = NULL;
    size_t buf_len;
    char value_str[16] = {0};

    buf_len = httpd_req_get_url_query_len(req) + 1;

    if (buf_len <= 1) {
      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_status(req, "400 Bad Request");
      return httpd_resp_send(req, "{\"ok\":false,\"message\":\"Missing val\"}", HTTPD_RESP_USE_STRLEN);
    }

    buf = (char *)malloc(buf_len);

    if (!buf) {
      httpd_resp_send_500(req);
      return ESP_FAIL;
    }

    if (
      httpd_req_get_url_query_str(req, buf, buf_len) != ESP_OK ||
      httpd_query_key_value(buf, "val", value_str, sizeof(value_str)) != ESP_OK
    ) {
      free(buf);
      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_status(req, "400 Bad Request");
      return httpd_resp_send(req, "{\"ok\":false,\"message\":\"Invalid val\"}", HTTPD_RESP_USE_STRLEN);
    }

    free(buf);

    int val = atoi(value_str);

    
    if (val < 3) val = 3;
    if (val > 8) val = 8;

    streamStopRequested = true;
    cameraSettingsBusy = true;


    vTaskDelay(500 / portTICK_PERIOD_MS);

    sensor_t *s = esp_camera_sensor_get();
    int res = -1;

    if (s && s->pixformat == PIXFORMAT_JPEG) {
      res = s->set_framesize(s, (framesize_t)val);
    }

    vTaskDelay(700 / portTICK_PERIOD_MS);

    cameraSettingsBusy = false;
    streamStopRequested = false;

    if (res < 0) {
      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_status(req, "500 Internal Server Error");
      return httpd_resp_send(req, "{\"ok\":false,\"message\":\"set_framesize failed\"}", HTTPD_RESP_USE_STRLEN);
    }

    char response[96];
    snprintf(response, sizeof(response), "{\"ok\":true,\"framesize\":%d}", val);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    return httpd_resp_send(req, response, strlen(response));
  }

  static int print_reg(char *p, char *end, sensor_t *s, uint16_t reg, uint32_t mask) {
    return snprintf(p, end - p, "\"0x%04x\":%d,", reg, s->get_reg(s, reg, mask));
  }

  static esp_err_t status_handler(httpd_req_t *req) {
    static char json_response[1024];

    sensor_t *s = esp_camera_sensor_get();
    char *p = json_response;
    char *end = json_response + sizeof(json_response);
    *p++ = '{';

    if (s->id.PID == OV5640_PID || s->id.PID == OV3660_PID) {
      for (int reg = 0x3400; reg < 0x3406; reg += 2) {
        p += print_reg(p, end, s, reg, 0xFFF);  //12 bit
      }
      p += print_reg(p, end, s, 0x3406, 0xFF);

      p += print_reg(p, end, s, 0x3500, 0xFFFF0);  //16 bit
      p += print_reg(p, end, s, 0x3503, 0xFF);
      p += print_reg(p, end, s, 0x350a, 0x3FF);   //10 bit
      p += print_reg(p, end, s, 0x350c, 0xFFFF);  //16 bit

      for (int reg = 0x5480; reg <= 0x5490; reg++) {
        p += print_reg(p, end, s, reg, 0xFF);
      }

      for (int reg = 0x5380; reg <= 0x538b; reg++) {
        p += print_reg(p, end, s, reg, 0xFF);
      }

      for (int reg = 0x5580; reg < 0x558a; reg++) {
        p += print_reg(p, end, s, reg, 0xFF);
      }
      p += print_reg(p, end, s, 0x558a, 0x1FF);  //9 bit
    } else if (s->id.PID == OV2640_PID) {
      p += print_reg(p, end, s, 0xd3, 0xFF);
      p += print_reg(p, end, s, 0x111, 0xFF);
      p += print_reg(p, end, s, 0x132, 0xFF);
    }

    p += snprintf(p, end - p, "\"xclk\":%u,", s->xclk_freq_hz / 1000000);
    p += snprintf(p, end - p, "\"pixformat\":%u,", s->pixformat);
    p += snprintf(p, end - p, "\"framesize\":%u,", s->status.framesize);
    p += snprintf(p, end - p, "\"quality\":%u,", s->status.quality);
    p += snprintf(p, end - p, "\"brightness\":%d,", s->status.brightness);
    p += snprintf(p, end - p, "\"contrast\":%d,", s->status.contrast);
    p += snprintf(p, end - p, "\"saturation\":%d,", s->status.saturation);
    p += snprintf(p, end - p, "\"sharpness\":%d,", s->status.sharpness);
    p += snprintf(p, end - p, "\"special_effect\":%u,", s->status.special_effect);
    p += snprintf(p, end - p, "\"wb_mode\":%u,", s->status.wb_mode);
    p += snprintf(p, end - p, "\"awb\":%u,", s->status.awb);
    p += snprintf(p, end - p, "\"awb_gain\":%u,", s->status.awb_gain);
    p += snprintf(p, end - p, "\"aec\":%u,", s->status.aec);
    p += snprintf(p, end - p, "\"aec2\":%u,", s->status.aec2);
    p += snprintf(p, end - p, "\"ae_level\":%d,", s->status.ae_level);
    p += snprintf(p, end - p, "\"aec_value\":%u,", s->status.aec_value);
    p += snprintf(p, end - p, "\"agc\":%u,", s->status.agc);
    p += snprintf(p, end - p, "\"agc_gain\":%u,", s->status.agc_gain);
    p += snprintf(p, end - p, "\"gainceiling\":%u,", s->status.gainceiling);
    p += snprintf(p, end - p, "\"bpc\":%u,", s->status.bpc);
    p += snprintf(p, end - p, "\"wpc\":%u,", s->status.wpc);
    p += snprintf(p, end - p, "\"raw_gma\":%u,", s->status.raw_gma);
    p += snprintf(p, end - p, "\"lenc\":%u,", s->status.lenc);
    p += snprintf(p, end - p, "\"hmirror\":%u,", s->status.hmirror);
    p += snprintf(p, end - p, "\"vflip\":%u,", s->status.vflip);
    p += snprintf(p, end - p, "\"dcw\":%u,", s->status.dcw);
    p += snprintf(p, end - p, "\"colorbar\":%u", s->status.colorbar);
  #if defined(LED_GPIO_NUM)
    p += snprintf(p, end - p, ",\"led_intensity\":%u", led_duty);
  #else
    p += snprintf(p, end - p, ",\"led_intensity\":%d", -1);
  #endif
    *p++ = '}';
    *p++ = 0;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, json_response, strlen(json_response));
  }

  static esp_err_t xclk_handler(httpd_req_t *req) {
    char *buf = NULL;
    char _xclk[32];

    if (parse_get(req, &buf) != ESP_OK) {
      return ESP_FAIL;
    }
    if (httpd_query_key_value(buf, "xclk", _xclk, sizeof(_xclk)) != ESP_OK) {
      free(buf);
      httpd_resp_send_404(req);
      return ESP_FAIL;
    }
    free(buf);

    int xclk = atoi(_xclk);
    log_i("Set XCLK: %d MHz", xclk);

    sensor_t *s = esp_camera_sensor_get();
    int res = s->set_xclk(s, LEDC_TIMER_0, xclk);
    if (res) {
      return httpd_resp_send_500(req);
    }

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
  }

  static esp_err_t reg_handler(httpd_req_t *req) {
    char *buf = NULL;
    char _reg[32];
    char _mask[32];
    char _val[32];

    if (parse_get(req, &buf) != ESP_OK) {
      return ESP_FAIL;
    }
    if (httpd_query_key_value(buf, "reg", _reg, sizeof(_reg)) != ESP_OK || httpd_query_key_value(buf, "mask", _mask, sizeof(_mask)) != ESP_OK
        || httpd_query_key_value(buf, "val", _val, sizeof(_val)) != ESP_OK) {
      free(buf);
      httpd_resp_send_404(req);
      return ESP_FAIL;
    }
    free(buf);

    int reg = atoi(_reg);
    int mask = atoi(_mask);
    int val = atoi(_val);
    log_i("Set Register: reg: 0x%02x, mask: 0x%02x, value: 0x%02x", reg, mask, val);

    sensor_t *s = esp_camera_sensor_get();
    int res = s->set_reg(s, reg, mask, val);
    if (res) {
      return httpd_resp_send_500(req);
    }

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
  }

  static esp_err_t greg_handler(httpd_req_t *req) {
    char *buf = NULL;
    char _reg[32];
    char _mask[32];

    if (parse_get(req, &buf) != ESP_OK) {
      return ESP_FAIL;
    }
    if (httpd_query_key_value(buf, "reg", _reg, sizeof(_reg)) != ESP_OK || httpd_query_key_value(buf, "mask", _mask, sizeof(_mask)) != ESP_OK) {
      free(buf);
      httpd_resp_send_404(req);
      return ESP_FAIL;
    }
    free(buf);

    int reg = atoi(_reg);
    int mask = atoi(_mask);
    sensor_t *s = esp_camera_sensor_get();
    int res = s->get_reg(s, reg, mask);
    if (res < 0) {
      return httpd_resp_send_500(req);
    }
    log_i("Get Register: reg: 0x%02x, mask: 0x%02x, value: 0x%02x", reg, mask, res);

    char buffer[20];
    const char *val = itoa(res, buffer, 10);
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, val, strlen(val));
  }

  static int parse_get_var(char *buf, const char *key, int def) {
    char _int[16];
    if (httpd_query_key_value(buf, key, _int, sizeof(_int)) != ESP_OK) {
      return def;
    }
    return atoi(_int);
  }

  static esp_err_t pll_handler(httpd_req_t *req) {
    char *buf = NULL;

    if (parse_get(req, &buf) != ESP_OK) {
      return ESP_FAIL;
    }

    int bypass = parse_get_var(buf, "bypass", 0);
    int mul = parse_get_var(buf, "mul", 0);
    int sys = parse_get_var(buf, "sys", 0);
    int root = parse_get_var(buf, "root", 0);
    int pre = parse_get_var(buf, "pre", 0);
    int seld5 = parse_get_var(buf, "seld5", 0);
    int pclken = parse_get_var(buf, "pclken", 0);
    int pclk = parse_get_var(buf, "pclk", 0);
    free(buf);

    log_i("Set Pll: bypass: %d, mul: %d, sys: %d, root: %d, pre: %d, seld5: %d, pclken: %d, pclk: %d", bypass, mul, sys, root, pre, seld5, pclken, pclk);
    sensor_t *s = esp_camera_sensor_get();
    int res = s->set_pll(s, bypass, mul, sys, root, pre, seld5, pclken, pclk);
    if (res) {
      return httpd_resp_send_500(req);
    }

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
  }

  static esp_err_t win_handler(httpd_req_t *req) {
    char *buf = NULL;

    if (parse_get(req, &buf) != ESP_OK) {
      return ESP_FAIL;
    }

    int startX = parse_get_var(buf, "sx", 0);
    int startY = parse_get_var(buf, "sy", 0);
    int endX = parse_get_var(buf, "ex", 0);
    int endY = parse_get_var(buf, "ey", 0);
    int offsetX = parse_get_var(buf, "offx", 0);
    int offsetY = parse_get_var(buf, "offy", 0);
    int totalX = parse_get_var(buf, "tx", 0);
    int totalY = parse_get_var(buf, "ty", 0);  
    int outputX = parse_get_var(buf, "ox", 0);
    int outputY = parse_get_var(buf, "oy", 0);
    bool scale = parse_get_var(buf, "scale", 0) == 1;
    bool binning = parse_get_var(buf, "binning", 0) == 1;
    free(buf);

    log_i(
      "Set Window: Start: %d %d, End: %d %d, Offset: %d %d, Total: %d %d, Output: %d %d, Scale: %u, Binning: %u", startX, startY, endX, endY, offsetX, offsetY,
      totalX, totalY, outputX, outputY, scale, binning  
    );
    sensor_t *s = esp_camera_sensor_get();
    int res = s->set_res_raw(s, startX, startY, endX, endY, offsetX, offsetY, totalX, totalY, outputX, outputY, scale, binning); 
    if (res) {
      return httpd_resp_send_500(req);
    }

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
  }

  static esp_err_t index_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    return httpd_resp_send(
      req,
      (const char *)control_index_html_gz,
      control_index_html_gz_len
    );
  }

  extern Servo panServo;
  extern Servo tiltServo;

  extern int currentPanAngle;
  extern int currentTiltAngle;
  extern int targetPanAngle;
  extern int targetTiltAngle;

  extern void setPanAngle(int angle);
  extern void setTiltAngle(int angle);
  extern void setCameraAngles(int pan, int tilt);
  extern void setCameraAnglesNow(int pan, int tilt);
  extern void stopServosAtCurrentPosition();


  static esp_err_t servo_handler(httpd_req_t *req) {
    char *buf = NULL;
    size_t buf_len;
    char angle_str[32] = {0};

    buf_len = httpd_req_get_url_query_len(req) + 1;

    if (buf_len > 1) {
      buf = (char *)malloc(buf_len);

      if (!buf) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
      }

      if (httpd_req_get_url_query_str(req, buf, buf_len) == ESP_OK) {
        if (httpd_query_key_value(buf, "angle", angle_str, sizeof(angle_str)) == ESP_OK) {
          int angle = atoi(angle_str);
          setPanAngle(angle);

          log_i("Pan servo moved to: %d degrees", currentPanAngle);
        }
      }

      free(buf);
    }

    char response[64];
    snprintf(response, sizeof(response), "{\"pan\":%d}", targetPanAngle);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    return httpd_resp_send(req, response, strlen(response));
  }

  static esp_err_t tilt_handler(httpd_req_t *req) {
    char *buf = NULL;
    size_t buf_len;
    char angle_str[32] = {0};

    buf_len = httpd_req_get_url_query_len(req) + 1;

    if (buf_len > 1) {
      buf = (char *)malloc(buf_len);

      if (!buf) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
      }

      if (httpd_req_get_url_query_str(req, buf, buf_len) == ESP_OK) {
        if (httpd_query_key_value(buf, "angle", angle_str, sizeof(angle_str)) == ESP_OK) {
          int angle = atoi(angle_str);
          setTiltAngle(angle);

          log_i("Tilt servo moved to: %d degrees", currentTiltAngle);
        }
      }

      free(buf);
    }

    char response[64];
    snprintf(response, sizeof(response), "{\"tilt\":%d}", targetTiltAngle);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    return httpd_resp_send(req, response, strlen(response));
  }

  static esp_err_t move_handler(httpd_req_t *req) {
    char *buf = NULL;
    size_t buf_len;

    char pan_str[32] = {0};
    char tilt_str[32] = {0};
    char smooth_str[8] = {0};

    int newPan = currentPanAngle;
    int newTilt = currentTiltAngle;


    bool smoothMove = true;

    buf_len = httpd_req_get_url_query_len(req) + 1;

    if (buf_len > 1) {
      buf = (char *)malloc(buf_len);

      if (!buf) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
      }

      if (httpd_req_get_url_query_str(req, buf, buf_len) == ESP_OK) {
        if (httpd_query_key_value(buf, "pan", pan_str, sizeof(pan_str)) == ESP_OK) {
          newPan = atoi(pan_str);
        }

        if (httpd_query_key_value(buf, "tilt", tilt_str, sizeof(tilt_str)) == ESP_OK) {
          newTilt = atoi(tilt_str);
        }

        if (httpd_query_key_value(buf, "smooth", smooth_str, sizeof(smooth_str)) == ESP_OK) {
          smoothMove = atoi(smooth_str) != 0;
        }

        if (smoothMove) {
          
          setCameraAngles(newPan, newTilt);
        } else {
         
          setCameraAnglesNow(newPan, newTilt);
        }

        log_i(
          "Camera moved: pan=%d tilt=%d smooth=%d",
          currentPanAngle,
          currentTiltAngle,
          smoothMove ? 1 : 0
        );
      }

      free(buf);
    }

    char response[96];

    snprintf(
      response,
      sizeof(response),
      "{\"pan\":%d,\"tilt\":%d}",
      currentPanAngle,
      currentTiltAngle
    );

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    return httpd_resp_send(req, response, strlen(response));
  }

  static esp_err_t servo_status_handler(httpd_req_t *req) {
    char response[96];

    snprintf(
      response,
      sizeof(response),
      "{\"pan\":%d,\"tilt\":%d}",
      currentPanAngle,
      currentTiltAngle
    );

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    return httpd_resp_send(req, response, strlen(response));
  }


  static esp_err_t servo_stop_handler(httpd_req_t *req) {
    stopServosAtCurrentPosition();

    char response[96];

    snprintf(
      response,
      sizeof(response),
      "{\"pan\":%d,\"tilt\":%d}",
      currentPanAngle,
      currentTiltAngle
    );

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    return httpd_resp_send(req, response, strlen(response));
  }

  String urlDecode(const char *text) {
    String decoded = "";

    while (*text) {
      if (*text == '%' && isxdigit((unsigned char)*(text + 1)) && isxdigit((unsigned char)*(text + 2))) {
        char hex[3] = { *(text + 1), *(text + 2), 0 };
        decoded += (char)strtol(hex, NULL, 16);
        text += 3;
      } else if (*text == '+') {
        decoded += ' ';
        text++;
      } else {
        decoded += *text;
        text++;
      }
    }

    return decoded;
  }

  static esp_err_t set_ap_password_handler(httpd_req_t *req) {
    char *buf = NULL;
    size_t buf_len;

    char password_str[96] = {0};
    char current_str[96] = {0};
    char target_str[24] = {0};

    buf_len = httpd_req_get_url_query_len(req) + 1;

    if (buf_len <= 1) {
      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_status(req, "400 Bad Request");
      return httpd_resp_send(
        req,
        "{\"ok\":false,\"message\":\"Missing query\"}",
        HTTPD_RESP_USE_STRLEN
      );
    }

    buf = (char *)malloc(buf_len);

    if (!buf) {
      httpd_resp_send_500(req);
      return ESP_FAIL;
    }

    if (httpd_req_get_url_query_str(req, buf, buf_len) != ESP_OK) {
      free(buf);
      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_status(req, "400 Bad Request");
      return httpd_resp_send(
        req,
        "{\"ok\":false,\"message\":\"Invalid query\"}",
        HTTPD_RESP_USE_STRLEN
      );
    }

    if (httpd_query_key_value(buf, "password", password_str, sizeof(password_str)) != ESP_OK) {
      free(buf);
      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_status(req, "400 Bad Request");
      return httpd_resp_send(
        req,
        "{\"ok\":false,\"message\":\"Missing new password\"}",
        HTTPD_RESP_USE_STRLEN
      );
    }

    if (httpd_query_key_value(buf, "current", current_str, sizeof(current_str)) != ESP_OK) {
      free(buf);
      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_status(req, "400 Bad Request");
      return httpd_resp_send(
        req,
        "{\"ok\":false,\"message\":\"Missing current password\"}",
        HTTPD_RESP_USE_STRLEN
      );
    }


    if (httpd_query_key_value(buf, "target", target_str, sizeof(target_str)) != ESP_OK) {
      strncpy(target_str, "ap", sizeof(target_str) - 1);
    }

    free(buf);

    String currentPassword = urlDecode(current_str);
    String newPassword = urlDecode(password_str);
    String target = urlDecode(target_str);

    currentPassword.trim();
    newPassword.trim();
    target.trim();

    String realPanelPassword = loadPanelPassword();

    if (currentPassword != realPanelPassword) {
      Serial.println("Password change rejected: wrong current panel password");

      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_status(req, "403 Forbidden");

      return httpd_resp_send(
        req,
        "{\"ok\":false,\"message\":\"Wrong current password\"}",
        HTTPD_RESP_USE_STRLEN
      );
    }

    if (target == "panel") {
      if (newPassword.length() < 4 || newPassword.length() > 63) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_status(req, "400 Bad Request");

        return httpd_resp_send(
          req,
          "{\"ok\":false,\"message\":\"Panel password must be 4-63 characters\"}",
          HTTPD_RESP_USE_STRLEN
        );
      }

      Preferences securityPrefs;
      securityPrefs.begin("security", false);
      securityPrefs.putString("panel_password", newPassword);
      securityPrefs.end();

      Serial.println("Panel password saved: [hidden]");

      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

      return httpd_resp_send(
        req,
        "{\"ok\":true,\"target\":\"panel\",\"message\":\"Panel password saved\"}",
        HTTPD_RESP_USE_STRLEN
      );
    }

    if (newPassword.length() < 8 || newPassword.length() > 63) {
      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_status(req, "400 Bad Request");

      return httpd_resp_send(
        req,
        "{\"ok\":false,\"message\":\"AP password must be 8-63 characters\"}",
        HTTPD_RESP_USE_STRLEN
      );
    }

    wifiPreferences.begin("wifi", false);
    wifiPreferences.putString("ap_password", newPassword);
    wifiPreferences.end();

    Serial.println("AP password saved: [hidden]");

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    return httpd_resp_send(
      req,
      "{\"ok\":true,\"target\":\"ap\",\"message\":\"AP password saved\"}",
      HTTPD_RESP_USE_STRLEN
    );
  }


  static esp_err_t reset_wifi_handler(httpd_req_t *req) {
    wifiPreferences.begin("wifi", false);
    wifiPreferences.remove("ssid");
    wifiPreferences.remove("password");
    wifiPreferences.end();

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");

    httpd_resp_send(
      req,
      (const char *)reset_wifi_html_gz,
      reset_wifi_html_gz_len
    );

    delay(1500);
    ESP.restart();

    return ESP_OK;
  }

  void startCameraServer() {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();

    config.max_uri_handlers = 34;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 5;
    config.send_wait_timeout = 5;
    config.stack_size = 8192;

    static protected_handler_t index_protected = { index_handler };
    static protected_handler_t status_protected = { status_handler };
    static protected_handler_t cmd_protected = { cmd_handler };
    static protected_handler_t safe_framesize_protected = { safe_framesize_handler };
    static protected_handler_t capture_protected = { capture_handler };
    static protected_handler_t bmp_protected = { bmp_handler };
    static protected_handler_t xclk_protected = { xclk_handler };
    static protected_handler_t reg_protected = { reg_handler };
    static protected_handler_t greg_protected = { greg_handler };
    static protected_handler_t pll_protected = { pll_handler };
    static protected_handler_t win_protected = { win_handler };
    static protected_handler_t servo_protected = { servo_handler };
    static protected_handler_t tilt_protected = { tilt_handler };
    static protected_handler_t move_protected = { move_handler };
    static protected_handler_t servo_status_protected = { servo_status_handler };
    static protected_handler_t servo_stop_protected = { servo_stop_handler };
    static protected_handler_t set_ap_password_protected = { set_ap_password_handler };
    static protected_handler_t reset_wifi_protected = { reset_wifi_handler };
    static protected_handler_t stream_protected = { stream_handler };

    httpd_uri_t login_get_uri = {
      .uri = "/login",
      .method = HTTP_GET,
      .handler = login_handler,
      .user_ctx = NULL
    };

    httpd_uri_t login_post_uri = {
      .uri = "/login",
      .method = HTTP_POST,
      .handler = login_handler,
      .user_ctx = NULL
    };

    httpd_uri_t logout_uri = {
      .uri = "/logout",
      .method = HTTP_GET,
      .handler = logout_handler,
      .user_ctx = NULL
    };

    httpd_uri_t index_uri = {
      .uri = "/",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &index_protected
    };

    httpd_uri_t status_uri = {
      .uri = "/status",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &status_protected
    };

    httpd_uri_t cmd_uri = {
      .uri = "/control",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &cmd_protected
    };

    httpd_uri_t safe_framesize_uri = {
      .uri = "/set-framesize",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &safe_framesize_protected
    };

    httpd_uri_t capture_uri = {
      .uri = "/capture",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &capture_protected
    };

    httpd_uri_t stream_uri = {
      .uri = "/stream",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &stream_protected
    };

    httpd_uri_t bmp_uri = {
      .uri = "/bmp",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &bmp_protected
    };

    httpd_uri_t xclk_uri = {
      .uri = "/xclk",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &xclk_protected
    };

    httpd_uri_t reg_uri = {
      .uri = "/reg",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &reg_protected
    };

    httpd_uri_t greg_uri = {
      .uri = "/greg",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &greg_protected
    };

    httpd_uri_t pll_uri = {
      .uri = "/pll",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &pll_protected
    };

    httpd_uri_t win_uri = {
      .uri = "/resolution",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &win_protected
    };

    httpd_uri_t servo_uri = {
      .uri = "/servo",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &servo_protected
    };

    httpd_uri_t tilt_uri = {
      .uri = "/tilt",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &tilt_protected
    };

    httpd_uri_t move_uri = {
      .uri = "/move",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &move_protected
    };

    httpd_uri_t servo_status_uri = {
      .uri = "/servo-status",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &servo_status_protected
    };

    httpd_uri_t servo_stop_uri = {
      .uri = "/servo-stop",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &servo_stop_protected
    };

    httpd_uri_t set_ap_password_uri = {
      .uri = "/set-ap-password",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &set_ap_password_protected
    };

    httpd_uri_t reset_wifi_uri = {
      .uri = "/reset-wifi",
      .method = HTTP_GET,
      .handler = auth_wrapper,
      .user_ctx = &reset_wifi_protected
    };

    ra_filter_init(&ra_filter, 20);

    log_i("Starting web server on port: '%u'", config.server_port);

    if (httpd_start(&camera_httpd, &config) == ESP_OK) {
      httpd_register_uri_handler(camera_httpd, &login_get_uri);
      httpd_register_uri_handler(camera_httpd, &login_post_uri);
      httpd_register_uri_handler(camera_httpd, &logout_uri);

      httpd_register_uri_handler(camera_httpd, &index_uri);
      httpd_register_uri_handler(camera_httpd, &cmd_uri);
      httpd_register_uri_handler(camera_httpd, &safe_framesize_uri);
      httpd_register_uri_handler(camera_httpd, &status_uri);
      httpd_register_uri_handler(camera_httpd, &capture_uri);
      httpd_register_uri_handler(camera_httpd, &bmp_uri);

      httpd_register_uri_handler(camera_httpd, &xclk_uri);
      httpd_register_uri_handler(camera_httpd, &reg_uri);
      httpd_register_uri_handler(camera_httpd, &greg_uri);
      httpd_register_uri_handler(camera_httpd, &pll_uri);
      httpd_register_uri_handler(camera_httpd, &win_uri);

      httpd_register_uri_handler(camera_httpd, &servo_uri);
      httpd_register_uri_handler(camera_httpd, &tilt_uri);
      httpd_register_uri_handler(camera_httpd, &move_uri);
      httpd_register_uri_handler(camera_httpd, &servo_status_uri);
      httpd_register_uri_handler(camera_httpd, &servo_stop_uri);
      httpd_register_uri_handler(camera_httpd, &set_ap_password_uri);
      httpd_register_uri_handler(camera_httpd, &reset_wifi_uri);
    }

    httpd_config_t stream_config = HTTPD_DEFAULT_CONFIG();

    stream_config.server_port = 81;
    stream_config.ctrl_port = 32769;
    stream_config.max_uri_handlers = 4;
    stream_config.lru_purge_enable = true;
    stream_config.recv_wait_timeout = 5;
    stream_config.send_wait_timeout = 5;
    stream_config.stack_size = 8192;

    log_i("Starting stream server on port: '%u'", stream_config.server_port);

    if (httpd_start(&stream_httpd, &stream_config) == ESP_OK) {
      httpd_register_uri_handler(stream_httpd, &stream_uri);
    }
  }

  void setupLedFlash() {
  #if defined(LED_GPIO_NUM)
    ledcAttach(LED_GPIO_NUM, 5000, 8);
  #else
    log_i("LED flash is disabled -> LED_GPIO_NUM undefined");
  #endif
  }
