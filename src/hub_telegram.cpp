// HTTPS to Telegram on a task of its own, on the core Wi-Fi runs on: a TLS handshake takes a second or so, and the loop
// that answers the sensors and the NVR must never wait for one. The loop hands it one request and later takes the answer;
// the server's certificate is checked against the root certificates built into the firmware. The path holds the bot's
// token, so nothing here logs it.
#include "hub_telegram.h"
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <string>

static const char BASE[] = "https://api.telegram.org";
static const size_t ANSWER_MOST = 32 * 1024;  // getUpdates' answer for 20 messages fits; past this it is cut, and not read
static const uint32_t STACK = 10 * 1024;      // TLS's handshake and certificate check; see telegramStackLeast

namespace {
class HubTelegram : public CamTelegramLink {
 public:
  bool send(const std::string& path, const std::string& body, const std::string& type) override {
    if (!begin()) return false;
    xSemaphoreTake(lock_, portMAX_DELAY);
    bool idle = state_ == IDLE;
    if (idle) {
      path_ = path;
      body_ = body;
      type_ = type;
      state_ = BUSY;
    }
    xSemaphoreGive(lock_);
    if (idle) xTaskNotifyGive(task_);
    return idle;
  }
  bool result(int& status, std::string& answer) override {
    if (!lock_) return false;
    xSemaphoreTake(lock_, portMAX_DELAY);
    bool done = state_ == DONE;
    if (done) {
      status = status_;
      answer.swap(answer_);
      std::string().swap(answer_);
      state_ = IDLE;
    }
    xSemaphoreGive(lock_);
    return done;
  }
  bool busy() const override {
    if (!lock_) return false;
    xSemaphoreTake(lock_, portMAX_DELAY);
    bool b = state_ != IDLE;
    xSemaphoreGive(lock_);
    return b;
  }
  uint32_t stackLeast() const { return task_ ? (uint32_t)uxTaskGetStackHighWaterMark(task_) : 0; }

 private:
  enum State { IDLE, BUSY, DONE };

  bool begin() {
    if (task_) return true;
    if (!lock_) lock_ = xSemaphoreCreateMutex();
    if (!lock_) return false;
    // Below Wi-Fi's own tasks, on core 0, so the loop on core 1 is untouched.
    return xTaskCreatePinnedToCore(run, "telegram", STACK, this, 1, &task_, 0) == pdPASS;
  }
  static void run(void* self) {
    for (;;) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      static_cast<HubTelegram*>(self)->work();
    }
  }
  void work() {
    xSemaphoreTake(lock_, portMAX_DELAY);
    std::string path, body, type;
    path.swap(path_);
    body.swap(body_);
    type.swap(type_);
    xSemaphoreGive(lock_);
    int status = 0;
    std::string answer;
    post(path, body, type, status, answer);
    wipe(path);
    xSemaphoreTake(lock_, portMAX_DELAY);
    status_ = status;
    answer_.swap(answer);
    state_ = DONE;
    xSemaphoreGive(lock_);
  }
  static void wipe(std::string& s) {  // the token, no longer needed, is not left in freed memory
    for (char& ch : s) ch = 0;
  }
  static void post(const std::string& path, const std::string& body, const std::string& type, int& status, std::string& answer) {
    std::string url = std::string(BASE) + path;
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.method = HTTP_METHOD_POST;
    cfg.timeout_ms = 15000;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.disable_auto_redirect = true;
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    wipe(url);
    if (!h) return;
    esp_http_client_set_header(h, "Content-Type", type.c_str());
    if (esp_http_client_open(h, (int)body.size()) == ESP_OK && esp_http_client_write(h, body.data(), (int)body.size()) == (int)body.size() &&
        esp_http_client_fetch_headers(h) >= 0) {
      status = esp_http_client_get_status_code(h);
      char buf[512];
      int n;
      while (answer.size() < ANSWER_MOST && (n = esp_http_client_read(h, buf, sizeof(buf))) > 0) answer.append(buf, n);
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
  }

  mutable SemaphoreHandle_t lock_ = nullptr;
  TaskHandle_t task_ = nullptr;
  State state_ = IDLE;
  std::string path_, body_, type_, answer_;
  int status_ = 0;
};

HubTelegram telegramLink;
}  // namespace

CamTelegramLink& hubTelegram() { return telegramLink; }
uint32_t telegramStackLeast() { return telegramLink.stackLeast(); }
