// YATA 1/10 ラジコン: スマホで操縦し、コックピットの映像を見る
// 基板: Seeed XIAO ESP32S3 Sense (Arduino core 3.x, PSRAM: OPI PSRAM)
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_camera.h>
#include <esp_http_server.h>
#include "page.h"

// ---- 配線 ----
constexpr int PIN_MOTOR_A = 1;  // D0 -> DRV8833 AIN1 と BIN1
constexpr int PIN_MOTOR_B = 2;  // D1 -> DRV8833 AIN2 と BIN2
constexpr int PIN_SERVO = 4;    // D3 -> サーボ信号

// ---- 調整 ----
constexpr int SERVO_CENTER_US = 1500;
constexpr int SERVO_RANGE_US = 350;    // 約 35 度。前輪の舵角は約 20 度。広げると車体に当たる
constexpr int SERVO_SIGN = 1;          // 左右が逆なら -1
constexpr int MOTOR_SIGN = 1;          // 前後が逆なら -1
constexpr float MAX_POWER = 0.6f;      // 最高出力 (0-1)
constexpr float SLEW_PER_S = 2.5f;     // 1 秒あたりの出力変化
constexpr bool CAMERA_ROTATE = false;  // 映像が上下逆なら true
constexpr uint32_t FAILSAFE_MS = 300;  // 指令が途切れたらモーターを止める
constexpr uint32_t RELEASE_MS = 2000;  // 操縦権を手放すまでの時間

// LEDC: カメラはチャンネル 0 / タイマー 3。モーターとサーボはタイマー 0 から順に割り当てられる
constexpr int CH_MOTOR_A = 2, CH_MOTOR_B = 3, CH_SERVO = 4;
constexpr int MOTOR_HZ = 20000, MOTOR_BITS = 10, SERVO_HZ = 50, SERVO_BITS = 14;

portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
float cmdSteer = 0, cmdPower = 0;
uint32_t cmdAt = 0;
int pilotFd = -1;
float power = 0;

void writeServo(float s) {
  const int us = SERVO_CENTER_US + SERVO_SIGN * (int)(constrain(s, -1.0f, 1.0f) * SERVO_RANGE_US);
  ledcWrite(PIN_SERVO, (uint32_t)((uint64_t)us * SERVO_HZ * (1 << SERVO_BITS) / 1000000));
}

void writeMotor(float p) {
  const uint32_t duty = (uint32_t)(fabsf(p) * ((1 << MOTOR_BITS) - 1));
  const bool fwd = p * MOTOR_SIGN >= 0;
  ledcWrite(PIN_MOTOR_A, fwd ? duty : 0);
  ledcWrite(PIN_MOTOR_B, fwd ? 0 : duty);
}

bool startCamera() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer = LEDC_TIMER_3;
  c.pin_d0 = 15; c.pin_d1 = 17; c.pin_d2 = 18; c.pin_d3 = 16;
  c.pin_d4 = 14; c.pin_d5 = 12; c.pin_d6 = 11; c.pin_d7 = 48;
  c.pin_xclk = 10; c.pin_pclk = 13; c.pin_vsync = 38; c.pin_href = 47;
  c.pin_sccb_sda = 40; c.pin_sccb_scl = 39;
  c.pin_pwdn = -1; c.pin_reset = -1;
  c.xclk_freq_hz = 20000000;
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = FRAMESIZE_VGA;
  c.jpeg_quality = 14;
  c.fb_count = 2;
  c.fb_location = CAMERA_FB_IN_PSRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;  // 遅れを減らすため、常に最新の画像を送る
  if (esp_camera_init(&c) != ESP_OK) return false;
  sensor_t *s = esp_camera_sensor_get();
  const bool base = s->id.PID == OV3660_PID;  // この型は初期状態で上下が逆
  s->set_vflip(s, base != CAMERA_ROTATE);
  s->set_hmirror(s, CAMERA_ROTATE);
  return true;
}

esp_err_t handlePage(httpd_req_t *r) {
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  return httpd_resp_send(r, PAGE, HTTPD_RESP_USE_STRLEN);
}

// 指令: "s,t" (操舵, 出力。どちらも -1..1)。先につないだ 1 台だけが操縦できる
esp_err_t handleControl(httpd_req_t *r) {
  if (r->method == HTTP_GET) return ESP_OK;
  uint8_t buf[32] = {};
  httpd_ws_frame_t f = {};
  f.payload = buf;
  const esp_err_t e = httpd_ws_recv_frame(r, &f, sizeof(buf) - 1);
  if (e != ESP_OK) return e;
  if (f.type != HTTPD_WS_TYPE_TEXT) return ESP_OK;
  float s, t;
  if (sscanf((const char *)buf, "%f,%f", &s, &t) != 2 || !isfinite(s) || !isfinite(t)) return ESP_OK;
  const int fd = httpd_req_to_sockfd(r);
  const uint32_t now = millis();
  bool ok;
  portENTER_CRITICAL(&mux);
  ok = pilotFd == fd || pilotFd < 0 || now - cmdAt > RELEASE_MS;
  if (ok) {
    pilotFd = fd;
    cmdSteer = constrain(s, -1.0f, 1.0f);
    cmdPower = constrain(t, -1.0f, 1.0f);
    cmdAt = now;
  }
  portEXIT_CRITICAL(&mux);
  char msg[2] = {ok ? '1' : '0', 0};
  httpd_ws_frame_t a = {};
  a.type = HTTPD_WS_TYPE_TEXT;
  a.payload = (uint8_t *)msg;
  a.len = 1;
  return httpd_ws_send_frame(r, &a);
}

esp_err_t handleStream(httpd_req_t *r) {
  httpd_resp_set_type(r, "multipart/x-mixed-replace;boundary=frame");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  char head[80];
  esp_err_t e = ESP_OK;
  while (e == ESP_OK) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) return ESP_FAIL;
    const int n = snprintf(head, sizeof(head),
                           "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n", (unsigned)fb->len);
    e = httpd_resp_send_chunk(r, head, n);
    if (e == ESP_OK) e = httpd_resp_send_chunk(r, (const char *)fb->buf, fb->len);
    if (e == ESP_OK) e = httpd_resp_send_chunk(r, "\r\n", 2);
    esp_camera_fb_return(fb);
  }
  return e;
}

void startServers(bool camera) {
  httpd_handle_t web = nullptr, video = nullptr;
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.lru_purge_enable = true;
  if (httpd_start(&web, &c) == ESP_OK) {
    httpd_uri_t page = {};
    page.uri = "/";
    page.method = HTTP_GET;
    page.handler = handlePage;
    httpd_register_uri_handler(web, &page);
    httpd_uri_t ws = {};
    ws.uri = "/ws";
    ws.method = HTTP_GET;
    ws.handler = handleControl;
    ws.is_websocket = true;
    httpd_register_uri_handler(web, &ws);
  }
  if (!camera) return;
  // 映像は別のサーバーで送り、操縦の指令を待たせない
  httpd_config_t v = HTTPD_DEFAULT_CONFIG();
  v.server_port = 81;
  v.ctrl_port = c.ctrl_port + 1;
  v.task_priority = c.task_priority - 1;
  v.send_wait_timeout = 2;
  if (httpd_start(&video, &v) == ESP_OK) {
    httpd_uri_t s = {};
    s.uri = "/stream";
    s.method = HTTP_GET;
    s.handler = handleStream;
    httpd_register_uri_handler(video, &s);
  }
}

// パスワードは初回起動時に作って基板に保存する
String wifiPassword() {
  Preferences p;
  p.begin("yata", false);
  String s = p.getString("pass", "");
  if (s.length() < 8) {
    const char set[] = "abcdefghjkmnpqrstuvwxyz23456789";
    s = "";
    for (int i = 0; i < 10; i++) s += set[esp_random() % (sizeof(set) - 1)];
    p.putString("pass", s);
  }
  p.end();
  return s;
}

void setup() {
  ledcAttachChannel(PIN_MOTOR_A, MOTOR_HZ, MOTOR_BITS, CH_MOTOR_A);
  ledcAttachChannel(PIN_MOTOR_B, MOTOR_HZ, MOTOR_BITS, CH_MOTOR_B);
  ledcAttachChannel(PIN_SERVO, SERVO_HZ, SERVO_BITS, CH_SERVO);
  writeMotor(0);
  writeServo(0);
  Serial.begin(115200);

  const bool camera = startCamera();
  WiFi.mode(WIFI_AP);
  const String pass = wifiPassword();
  WiFi.softAP("YATA-RC", pass.c_str(), 6, 0, 2);
  WiFi.setSleep(false);
  startServers(camera);

  delay(1500);
  Serial.printf("camera: %s\nWi-Fi: YATA-RC\npassword: %s\nhttp://%s/\n", camera ? "ok" : "NG", pass.c_str(),
                WiFi.softAPIP().toString().c_str());
}

void loop() {
  static uint32_t last = millis();
  const uint32_t now = millis();
  const float dt = (now - last) / 1000.0f;
  last = now;

  float s, t;
  bool live;
  portENTER_CRITICAL(&mux);
  live = pilotFd >= 0 && millis() - cmdAt < FAILSAFE_MS;
  s = cmdSteer;
  t = cmdPower;
  portEXIT_CRITICAL(&mux);

  if (!live) {
    power = 0;  // 通信が切れたらすぐ止める
  } else {
    const float target = t * MAX_POWER, step = SLEW_PER_S * dt;
    power += constrain(target - power, -step, step);
    writeServo(s);
  }
  writeMotor(power);
  delay(10);
}
