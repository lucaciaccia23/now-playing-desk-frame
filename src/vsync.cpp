#include "vsync.h"
#include "panel.h"

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// Panel timing, derived from panel.h: 518 x 508 clocks per frame, so at
// 16 MHz a line is 32.375 us and a frame 16.447 ms (60.8 Hz). Lines are timed
// in nanoseconds because 32.375 us is not a whole number of microseconds.
#define VS_HTOTAL   (SCREEN_W + RGB_HSYNC_FRONT + RGB_HSYNC_PULSE + RGB_HSYNC_BACK)
#define VS_VTOTAL   (SCREEN_H + RGB_VSYNC_FRONT + RGB_VSYNC_PULSE + RGB_VSYNC_BACK)
#define VS_LINE_NS  ((uint32_t)((1000000000ULL * VS_HTOTAL) / RGB_PCLK_HZ))
#define VS_FRAME_US ((uint32_t)(((uint64_t)VS_LINE_NS * VS_VTOTAL) / 1000ULL))

// Lines between the falling edge and the first visible row: the sync pulse
// itself and then the back porch.
#define VS_BLANK_LINES (RGB_VSYNC_PULSE + RGB_VSYNC_BACK)

// Row n of the framebuffer is scanned out this many microseconds after the
// falling edge.
static inline uint32_t rowUs(int row) {
  return (uint32_t)(((uint64_t)VS_LINE_NS * (VS_BLANK_LINES + row)) / 1000ULL);
}

static volatile uint32_t s_lastUs   = 0;
static volatile uint32_t s_frames   = 0;
static TaskHandle_t      s_wake     = nullptr;
static bool              s_started  = false;

// Interrupt handler. Kept tiny and in IRAM (IRAM_ATTR), because a handler in
// flash crashes if it runs while flash is busy.
static void IRAM_ATTR onVsync(void *) {
  s_lastUs = (uint32_t)esp_timer_get_time();
  s_frames++;

  BaseType_t woken = pdFALSE;
  if (s_wake) vTaskNotifyGiveFromISR(s_wake, &woken);
  if (woken) portYIELD_FROM_ISR();
}

void vsyncBegin() {
  if (s_started) return;
  s_started = true;

  // Falling edge: VSYNC idles high and pulses low, so the falling edge starts
  // the blanking interval.
  attachInterruptArg(digitalPinToInterrupt(PIN_VSYNC), onVsync, nullptr, FALLING);

  Serial.printf("[vsync] attached to GPIO %d: %u x %u, %u ns/line, "
                "%u us/frame, %u.%u Hz nominal\n",
                PIN_VSYNC, (unsigned)VS_HTOTAL, (unsigned)VS_VTOTAL,
                (unsigned)VS_LINE_NS, (unsigned)VS_FRAME_US,
                (unsigned)(1000000UL / VS_FRAME_US),
                (unsigned)((10000000UL / VS_FRAME_US) % 10));
}

void vsyncWakeTask(TaskHandle_t t) { s_wake = t; }

int32_t vsyncUsSince() {
  if (!s_started) return -1;
  return (int32_t)((uint32_t)micros() - s_lastUs);
}

bool vsyncLive() {
  if (!s_started) return false;
  const int32_t since = vsyncUsSince();
  // Three frames without an edge means the signal is gone.
  return since >= 0 && (uint32_t)since < VS_FRAME_US * 3;
}

bool vsyncAwaitSafe(int bandTop, uint32_t needUs) {
  if (!vsyncLive()) return false;

  // The write must finish before the beam arrives at the top of the band.
  const uint32_t arriveUs = rowUs(bandTop);
  if (needUs + 200 >= arriveUs) return false;   // no window this large exists

  const int32_t since = vsyncUsSince();
  if (since < 0) return false;

  // Already inside the window: the normal case, since this runs right after
  // the VSYNC wake-up.
  if ((uint32_t)since + needUs + 200 < arriveUs) return true;

  // The beam is in or below the band. Sleep until the next edge, with a 50 ms
  // timeout so a stopped panel cannot hang the caller.
  const uint32_t before = s_frames;
  const uint32_t guard  = millis() + 50;
  while (s_frames == before && (int32_t)(millis() - guard) < 0) {
    ulTaskNotifyTake(pdTRUE, 1);
  }
  return s_frames != before;
}

// For writes too big to finish before the beam reaches them (a full repaint).
// Instead of racing ahead of the beam, write each band just after the beam
// has passed it, which leaves most of a frame before it comes back.
bool vsyncAwaitBehind(int bandTop, int bandBot, uint32_t needUs) {
  if (!vsyncLive()) return false;

  const uint32_t arriveUs = rowUs(bandTop);        // beam enters the band
  const uint32_t leaveUs  = rowUs(bandBot + 1);    // and leaves it

  const uint32_t guard = millis() + 50;
  while ((int32_t)(millis() - guard) < 0) {
    const int32_t since = vsyncUsSince();
    if (since < 0) return false;

    uint32_t budget;
    if ((uint32_t)since >= leaveUs) {
      // Beam below the band: the rest of this frame plus the run to the band.
      budget = (VS_FRAME_US - (uint32_t)since) + arriveUs;
    } else if ((uint32_t)since + needUs + 200 < arriveUs) {
      // Beam has not reached the band yet and we can be done before it does.
      budget = arriveUs - (uint32_t)since;
    } else {
      // Beam is inside the band, or close enough that we would not finish.
      budget = 0;
    }

    if (budget > needUs + 200) return true;
    ulTaskNotifyTake(pdTRUE, 1);
  }
  return false;
}
