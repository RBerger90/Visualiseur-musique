#include <Arduino.h>
#include <driver/i2s.h>
#include <arduinoFFT.h>
#include "Config.h"
#include "LedEffects.h"
#include "EncoderA.h"
#include "EncoderB.h"
#include "Button.h"
#include "Fader.h"
#include "Settings.h"

#define I2S_WS 15
#define I2S_SD 13
#define I2S_SCK 2
#define I2S_PORT I2S_NUM_0
#define BUFFER_LEN 256

#define ENCODER_A_CLK_PIN 32
#define ENCODER_A_DT_PIN 33
#define BUTTON_A_PIN 27

#define ENCODER_B_CLK_PIN 25
#define ENCODER_B_DT_PIN 26
#define BUTTON_B_PIN 14

// Fader wiper (OUTA). ADC1 input-only pin: it can only read, which is
// exactly what a wiper driven by the fader's voltage divider needs.
#define FADER_PIN 34

// Mic sensitivity levels selectable via the encoder, one detent = one
// level. Tighter around 1.0x (the default value), wider apart toward the
// extremes.
const float MIC_SENSITIVITY_LEVELS[] = {0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 2.5, 3.0};
const int MIC_SENSITIVITY_LEVEL_COUNT =
    sizeof(MIC_SENSITIVITY_LEVELS) / sizeof(MIC_SENSITIVITY_LEVELS[0]);

// What the encoder currently modifies; its button (a click on the shaft)
// advances to the next mode. The order declared here is the click cycle
// order. The EFFECT mode is first: rotating the encoder there cycles the
// visual gallery (it used to live on encoder B rotation, which now browses
// the saved user preset slots instead).
enum PotMode
{
  POT_MODE_EFFECT,
  POT_MODE_MIC_SENSITIVITY,
  POT_MODE_ANIM_SPEED,
  POT_MODE_COLOR_PALETTE,
  POT_MODE_HUE_ROTATION,
  POT_MODE_SATURATION,
  POT_MODE_COUNT
};

PotMode potMode = POT_MODE_MIC_SENSITIVITY;

// Preset currently displayed; encoder B (rotation) cycles the gallery. A
// preset pairs one visual effect with the parameter values it is shown
// with (palette, hue, saturation...). The order declared here is the
// rotation order. Snake fill and scrolling text still exist in LedEffects
// but are out of the gallery for now.
enum PresetMode
{
  PRESET_SPECTRUM_BARS,
  PRESET_SYMMETRIC_BARS,
  PRESET_BARS_INVERTED,
  PRESET_BARS_HOPPERS,
  PRESET_MODE_COUNT
};

PresetMode presetMode = PRESET_SPECTRUM_BARS;

// User preset slots (saved by a long press on button B, browsed by short
// presses). Empty until the first successful slot blob load: a slot only
// becomes usable once occupied.
PresetSlotData presetSlots[PRESET_SLOT_COUNT] = {};

// Browser (slot column) visibility and selection. The browser reuses the
// param HUD's 3 s inactivity timeout: presetBrowserShownAt is refreshed
// by every click or save, and the column disappears PARAM_HUD_DURATION_MS
// after the last one.
bool presetBrowserVisible = false;
int presetBrowserIndex = 0;
unsigned long presetBrowserShownAt = 0;

// "All slots full" message: shown for PARAM_HUD_DURATION_MS after a save
// attempt with no free slot, replacing the visual for that time (the
// scrolling text takes over the whole matrix).
unsigned long pleinMessageShownAt = 0;

// Current index into MIC_SENSITIVITY_LEVELS (2 = 1.0x, the default value).
int micSensitivityLevel = 2;

// Multiplies the frequency band amplitude in computeBands(): higher = quiet
// sounds move the matrix more.
float micSensitivity = MIC_SENSITIVITY_LEVELS[micSensitivityLevel];

// Delay (ms) added to every frame on top of the normal processing time, to
// slow down the overall display rate and make it less strobe-like.
// Descending order (index 0 = slowest) so animSpeedLevel follows the same
// rotation convention as the other modes (a detent in the "increase"
// direction also fills up the HUD bar, no separate inversion needed).
const uint16_t FRAME_DELAY_LEVELS_MS[] = {100, 75, 50, 35, 20, 10, 5, 0};
const int FRAME_DELAY_LEVEL_COUNT =
    sizeof(FRAME_DELAY_LEVELS_MS) / sizeof(FRAME_DELAY_LEVELS_MS[0]);

// Current index into FRAME_DELAY_LEVELS_MS (last index = 0ms delay, the
// behavior before this setting existed).
int animSpeedLevel = FRAME_DELAY_LEVEL_COUNT - 4;

// Palette currently used by effectSpectrumBars().
PaletteMode colorPalette = PALETTE_RAINBOW_STATIC_H;

// Step applied to baseHue (0-255) per encoder detent in rotation mode.
const uint8_t HUE_ROTATION_STEP = 4;

// Current base hue (source color for PALETTE_SOLID and the gradients).
uint8_t baseHue = HUE_PINK;

// Step applied to saturation (0-255) per encoder detent. Unlike baseHue,
// this doesn't loop: going past an extremity wouldn't make sense here (255
// doesn't "become" 0 again once exceeded).
const int SATURATION_STEP = 8;

// Current saturation of the palette colors (255 = fully saturated).
uint8_t saturation = 255;

// Fader (sliding potentiometer) → overall brightness. Read raw (0-4095)
// then mapped so the ends of the travel stay usable: 5 keeps a faint glow
// instead of switching off, 250 avoids the very top of FastLED's range.
const int FADER_BRIGHTNESS_MIN = 5;
const int FADER_BRIGHTNESS_MAX = 250;

// Raw values measured at the two ends of the physical travel, NOT the
// ADC's theoretical 0-4095: the ESP32 ADC (11 dB attenuation) saturates
// around 2.45-2.6V, so with the fader dividing 3.3V the top ~1cm of
// travel all reads 4095. Mapping over the real range spreads brightness
// across the whole travel; the Serial print shows the raw value to
// re-measure these if the wiring or supply changes.
const int FADER_RAW_MIN = 0;
const int FADER_RAW_MAX = 1950;

// The brightness only updates when the raw reading moves more than this
// many ADC units away from the last *applied* position. Comparing against
// the applied value (not the previous read) anchors the threshold: the
// ADC noise around a static wiper stays inside the deadband instead of
// accumulating read after read into a slow drift of the brightness.
// Sized above the measured +-50 rest noise of this ADC + fader combo.
const int FADER_DEADBAND = 20;

// Raw fader position currently applied to the LEDs. faderApplied stays
// false until the first frame, so the startup brightness always comes
// from the actual wiper position (ledEffectsSetup() hardcodes 30 until
// then).
int appliedFaderRaw = 0;
bool faderApplied = false;

// Values to persist across power cycles, kept in sync with the working
// globals below: every change marks them dirty, and Settings commits them
// to NVS a couple of seconds after the last change (unplugging the device
// is the only "power off" it has, so there is no save-at-shutdown).
// Initialized with the same defaults as the globals, then overwritten by
// settingsLoad(): a field absent from flash (fresh flash, new field) keeps
// the default here.
PersistedSettings settings = {
    (uint8_t)PRESET_SPECTRUM_BARS,
    0, // activeSlot, slot 0 by default until one is picked
    2, // micSensitivityLevel, same default as micSensitivityLevel below
    FRAME_DELAY_LEVEL_COUNT - 4,
    PALETTE_RAINBOW_STATIC_H,
    HUE_PINK,
    255};

// Settings indicator (effectParamHud): stays displayed for this long after
// the last change (click or rotation), then disappears.
const unsigned long PARAM_HUD_DURATION_MS = 3000;

// Stays false until a change has ever happened, so the indicator doesn't
// show at startup.
bool paramHudTriggered = false;
unsigned long paramHudShownAt = 0;

// Button events observed outside the main event-handling pass of loop()
// (during the frame delay at the end) are buffered here instead of being
// dropped: at the slowest anim speed the blocking delay lasts 100 ms, a
// whole short click (press AND release) can happen inside it, and a
// button polled only once per loop would miss it. MAX_PENDING_B is far
// above what a human can produce between two frames.
const int MAX_PENDING_B = 8;
int pendingAPresses = 0;
ButtonEvent pendingBEvents[MAX_PENDING_B];
int pendingBCount = 0;

const uint16_t SAMPLES = 512;
const uint32_t SAMPLE_RATE = 16000;

double vReal[SAMPLES];
double vImag[SAMPLES];
float bands[MATRIX_WIDTH];

ArduinoFFT<double> FFT(vReal, vImag, SAMPLES, SAMPLE_RATE);

int32_t rawSamples[SAMPLES];

int32_t convertSample(int32_t x)
{
  x = x >> 8;
  if (x & 0x00800000)
    x |= 0xFF000000;
  return x;
}

int32_t samples[BUFFER_LEN];

void setupI2S()
{
  i2s_config_t i2s_config = {
      .mode = i2s_mode_t(I2S_MODE_MASTER | I2S_MODE_RX),
      .sample_rate = 44100,
      .bits_per_sample = i2s_bits_per_sample_t(16),
      .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
      .communication_format = i2s_comm_format_t(I2S_COMM_FORMAT_STAND_I2S),
      .intr_alloc_flags = 0, // default interrupt priority
      .dma_buf_count = 8,
      .dma_buf_len = BUFFER_LEN,
      .use_apll = false};

  i2s_pin_config_t pin_config = {
      .bck_io_num = I2S_SCK,
      .ws_io_num = I2S_WS,
      .data_out_num = I2S_PIN_NO_CHANGE,
      .data_in_num = I2S_SD};

  i2s_driver_install(I2S_PORT, &i2s_config, 0, NULL);
  i2s_set_pin(I2S_PORT, &pin_config);
  i2s_zero_dma_buffer(I2S_PORT);
}

void captureSamples()
{
  size_t bytesRead = 0;
  i2s_read(I2S_PORT, rawSamples, sizeof(rawSamples), &bytesRead, portMAX_DELAY);

  for (int i = 0; i < SAMPLES; i++)
  {
    vReal[i] = (double)convertSample(rawSamples[i]);
    vImag[i] = 0.0;
  }
}

void computeBands()
{
  const float bandGain[MATRIX_WIDTH] = {
      0.20, 0.25, 0.35, 0.50, 0.65, 0.80,
      0.90, 1.00, 1.00, 1.00, 1.00, 1.00,
      1.05, 1.05, 1.10, 1.10, 1.15, 1.15,
      1.20, 1.20, 1.25, 1.25, 1.30, 1.30};

  const float noiseFloor[MATRIX_WIDTH] = {
      2500, 2200, 1800, 1500, 1200, 1000,
      900, 800, 750, 700, 650, 650,
      600, 600, 550, 550, 500, 500,
      500, 500, 450, 450, 450, 450};

  for (int i = 0; i < MATRIX_WIDTH; i++)
    bands[i] = 0;
  int counts[MATRIX_WIDTH] = {0};

  FFT.windowing(FFT_WIN_TYP_HAMMING, FFT_FORWARD);
  FFT.compute(FFT_FORWARD);
  FFT.complexToMagnitude();

  for (int bin = 6; bin < SAMPLES / 2; bin++)
  {
    int band = map(bin, 6, (SAMPLES / 2) - 1, 0, MATRIX_WIDTH - 1);
    bands[band] += vReal[bin];
    counts[band]++;
  }

  for (int i = 0; i < MATRIX_WIDTH; i++)
  {
    if (counts[i] > 0)
      bands[i] /= counts[i];

    bands[i] -= noiseFloor[i];
    if (bands[i] < 0)
      bands[i] = 0;

    bands[i] *= bandGain[i] * micSensitivity;
  }
}

void removeDC()
{
  double mean = 0;

  for (int i = 0; i < SAMPLES; i++)
  {
    mean += vReal[i];
  }
  mean /= SAMPLES;

  for (int i = 0; i < SAMPLES; i++)
  {
    vReal[i] -= mean;
  }
}

// Pushes one saved slot's snapshot into the working globals, the
// persisted settings and the LedEffects setters: the exact same flow
// setup() runs at boot, so a slot applied live looks identical to the
// same state restored after a power cycle. Only meaningful for an
// occupied slot.
// Factory-default snapshot: what an unoccupied (blue) slot applies. Kept
// in sync with the defaults of the working globals in setup().
PresetSlotData defaultSlotData()
{
  PresetSlotData data = {};
  data.occupied = false;
  data.effect = (uint8_t)PRESET_SPECTRUM_BARS;
  data.palette = (uint8_t)PALETTE_RAINBOW_STATIC_H;
  data.hue = HUE_PINK;
  data.saturation = 255;
  data.animSpeedLevel = FRAME_DELAY_LEVEL_COUNT - 4;
  data.micSensitivityLevel = 2;
  return data;
}

void applyPresetSlot(int slot)
{
  const PresetSlotData &data =
      presetSlots[slot].occupied ? presetSlots[slot] : defaultSlotData();

  presetMode = (PresetMode)constrain((int)data.effect, 0, PRESET_MODE_COUNT - 1);
  colorPalette = (PaletteMode)constrain((int)data.palette, 0, PALETTE_MODE_COUNT - 1);
  baseHue = data.hue;
  saturation = data.saturation;
  animSpeedLevel = constrain((int)data.animSpeedLevel, 0, FRAME_DELAY_LEVEL_COUNT - 1);
  micSensitivityLevel = constrain((int)data.micSensitivityLevel, 0, MIC_SENSITIVITY_LEVEL_COUNT - 1);
  micSensitivity = MIC_SENSITIVITY_LEVELS[micSensitivityLevel];

  settings.presetMode = (uint8_t)presetMode;
  settings.activeSlot = (uint8_t)slot;
  settings.colorPalette = colorPalette;
  settings.baseHue = baseHue;
  settings.saturation = saturation;
  settings.animSpeedLevel = animSpeedLevel;
  settings.micSensitivityLevel = micSensitivityLevel;
  settingsMarkDirty();

  ledEffectsSetPalette(colorPalette);
  ledEffectsSetHue(baseHue);
  ledEffectsSetSaturation(saturation);
}

// Saves the current parameter set into the slot the browser points at:
// snapshot, immediate flash write (a slot save is a deliberate long press,
// a couple of times per session at most, so no deferred commit needed),
// and the slot becomes the active one.
void saveCurrentParamsToSlot(int slot)
{
  PresetSlotData &data = presetSlots[slot];
  data.occupied = true;
  data.effect = (uint8_t)presetMode;
  data.palette = (uint8_t)colorPalette;
  data.hue = baseHue;
  data.saturation = saturation;
  data.animSpeedLevel = (uint8_t)animSpeedLevel;
  data.micSensitivityLevel = (uint8_t)micSensitivityLevel;

  settingsSaveSlots(presetSlots);

  settings.activeSlot = (uint8_t)slot;
  settingsMarkDirty();
}

// Color of one browser cell: a saved slot is green, an unoccupied one is
// blue (it still applies: the factory-default parameter set). The active
// slot is NOT colored differently: the brightness does that (the selected
// cell is drawn at full brightness, the others dimmed), and the selected
// cell is normally the active one anyway.
CRGB browserCellColor(int slot)
{
  return presetSlots[slot].occupied ? CRGB::Green : CRGB::Blue;
}

void setup()
{
  Serial.begin(115200);
  delay(500);
  pinMode(BUTTON_A_PIN, INPUT_PULLUP);
  pinMode(BUTTON_B_PIN, INPUT_PULLUP);
  encoderASetup(ENCODER_A_CLK_PIN, ENCODER_A_DT_PIN);
  encoderBSetup(ENCODER_B_CLK_PIN, ENCODER_B_DT_PIN);
  faderSetup(FADER_PIN);
  setupI2S();

  // Restore the last saved state over the defaults: a fresh flash (empty
  // NVS) keeps the defaults, a re-plug comes back exactly where the user
  // left it. The working globals are initialized from the restored values
  // right after; the palette lives inside LedEffects, so it gets pushed
  // through its setter.
  settingsLoad(&settings);
  presetMode = (PresetMode)constrain((int)settings.presetMode, 0, PRESET_MODE_COUNT - 1);
  settings.activeSlot = constrain((int)settings.activeSlot, 0, PRESET_SLOT_COUNT - 1);
  micSensitivityLevel = constrain(settings.micSensitivityLevel, 0, MIC_SENSITIVITY_LEVEL_COUNT - 1);
  micSensitivity = MIC_SENSITIVITY_LEVELS[micSensitivityLevel];
  animSpeedLevel = constrain(settings.animSpeedLevel, 0, FRAME_DELAY_LEVEL_COUNT - 1);
  colorPalette = (PaletteMode)constrain((int)settings.colorPalette, 0, PALETTE_MODE_COUNT - 1);
  baseHue = settings.baseHue;
  saturation = settings.saturation;

  // Slot snapshots: a missing blob (fresh flash) leaves the slots empty,
  // which is exactly what the zero-initialized array above represents.
  settingsLoadSlots(presetSlots);

  ledEffectsSetup();
  ledEffectsSetPalette(colorPalette);
  ledEffectsSetHue(baseHue);
  ledEffectsSetSaturation(saturation);
}

// One click on button A: advance to the next parameter mode. Extracted
// from loop() so buffered presses (see MAX_PENDING_B) run through the
// exact same code path as an event read at the top of the frame.
void handleButtonAPress()
{
  potMode = (PotMode)((potMode + 1) % POT_MODE_COUNT);

  paramHudTriggered = true;
  paramHudShownAt = millis();
}

// One button B event: browser open/step or save/reset. Extracted for the
// same reason as handleButtonAPress(): events can also arrive during the
// frame delay (they are queued there), and this handler must run
// identically for both sources.
// One button B event. Only LONG presses do something now: the browser is
// navigated with the encoder B rotation, not with clicks. A SHORT click is
// ignored (explicitly guarded, so it can never fall into the long-press
// branch by accident).
void handleButtonBEvent(ButtonEvent buttonBEvent)
{
    if (buttonBEvent == BUTTON_EVENT_LONG_PRESS)
    {
      if (presetBrowserVisible)
      {
        // Reset: the slot goes back to the factory defaults (blue), and
        // those defaults are applied right away (it stays selected, so it
        // also becomes the active slot with its base parameters).
        presetSlots[presetBrowserIndex] = defaultSlotData();
        settingsSaveSlots(presetSlots);
        applyPresetSlot(presetBrowserIndex);
        presetBrowserShownAt = millis();
      }
      else
      {
        // Save the current parameters into the first free slot (lowest
        // index first); if all 8 are occupied, just say so.
        int freeSlot = -1;
        for (int slot = 0; slot < PRESET_SLOT_COUNT; slot++)
        {
          if (!presetSlots[slot].occupied)
          {
            freeSlot = slot;
            break;
          }
        }

        if (freeSlot < 0)
          pleinMessageShownAt = millis();
        else
        {
          saveCurrentParamsToSlot(freeSlot);
          presetBrowserIndex = freeSlot;
          presetBrowserVisible = true;
          presetBrowserShownAt = millis();
        }
      }
    }
}

void loop()
{
  // Drain the buffered button events first (they arrived during the
  // previous frame's delay, see the end of loop()): same handling path,
  // in arrival order, whether they happened mid-delay or mid-frame.
  while (pendingAPresses > 0)
  {
    pendingAPresses--;
    handleButtonAPress();
  }
  for (int i = 0; i < pendingBCount; i++)
    handleButtonBEvent(pendingBEvents[i]);
  pendingBCount = 0;

  // Commit the settings to NVS when the 2s settling delay after the last
  // change has elapsed. Early in the frame so a change in this same frame
  // starts the timer from here, not at the next frame.
  settingsUpdate(settings);

  if (buttonPressed(BUTTON_A_PIN))
    handleButtonAPress();

  // Drain the encoder every frame even outside mic sensitivity mode, so a
  // movement made in another mode doesn't get applied all at once when
  // coming back to this one.
  // Rotation inverted for BOTH encoders and all modes: a detent in the
  // clockwise direction now does what counter-clockwise did (and vice
  // versa). Negating once here at the source is enough; every consumer
  // (modes, gallery, browser, HUD bars) keeps its own logic.
  int encoderADelta = -encoderARead();
  int encoderBDelta = -encoderBRead();

  if (encoderADelta != 0)
  {
    paramHudTriggered = true;
    paramHudShownAt = millis();

    switch (potMode)
    {
    case POT_MODE_EFFECT:
    {
      // One detent = the next/previous effect of the gallery, circular
      // wraparound (a gallery has no bounds, like the palettes).
      int nextPreset = ((int)presetMode + encoderADelta) % PRESET_MODE_COUNT;
      if (nextPreset < 0)
        nextPreset += PRESET_MODE_COUNT;
      presetMode = (PresetMode)nextPreset;

      settings.presetMode = (uint8_t)presetMode;
      settingsMarkDirty();
      break;
    }
    case POT_MODE_MIC_SENSITIVITY:
      // One detent = one level; clamped at the extremities (no wraparound, a
      // sensitivity doesn't "restart" at 0.5x once 3.0x is exceeded).
      micSensitivityLevel = constrain(
          micSensitivityLevel + encoderADelta, 0, MIC_SENSITIVITY_LEVEL_COUNT - 1);
      micSensitivity = MIC_SENSITIVITY_LEVELS[micSensitivityLevel];
      settings.micSensitivityLevel = micSensitivityLevel;
      settingsMarkDirty();
      break;
    case POT_MODE_ANIM_SPEED:
      // One detent = one level; clamped like micSensitivity (no wraparound, a
      // speed doesn't "become" the slowest again once the fastest is
      // exceeded). The delay is applied at the end of loop(), not here.
      animSpeedLevel = constrain(
          animSpeedLevel + encoderADelta, 0, FRAME_DELAY_LEVEL_COUNT - 1);
      settings.animSpeedLevel = animSpeedLevel;
      settingsMarkDirty();
      break;
    case POT_MODE_COLOR_PALETTE:
      // One detent = the next/previous palette, with circular wraparound
      // (unlike micSensitivity, a palette has no bounds).
      if (encoderADelta != 0)
      {
        int nextPalette = ((int)colorPalette + encoderADelta) % PALETTE_MODE_COUNT;
        if (nextPalette < 0)
          nextPalette += PALETTE_MODE_COUNT;

        colorPalette = (PaletteMode)nextPalette;
        ledEffectsSetPalette(colorPalette);
        settings.colorPalette = colorPalette;
        settingsMarkDirty();
      }
      break;
    case POT_MODE_HUE_ROTATION:
      // baseHue is a uint8_t: the addition wraps around naturally on 0-255,
      // no need to clamp it like micSensitivityLevel.
      baseHue += encoderADelta * HUE_ROTATION_STEP;
      ledEffectsSetHue(baseHue);
      settings.baseHue = baseHue;
      settingsMarkDirty();
      break;
    case POT_MODE_SATURATION:
      saturation = constrain((int)saturation + encoderADelta * SATURATION_STEP, 0, 255);
      ledEffectsSetSaturation(saturation);
      settings.saturation = saturation;
      settingsMarkDirty();
      break;
    default:
      // Modes not wired to the encoder yet.
      break;
    }
  }

  // Button B drives the user preset slots. Every slot has a factory-
  // default parameter set, so "empty" (blue) slots are applied like saved
  // ones: short click = open the browser (first click lands on the active
  // slot WITHOUT applying it, so the current parameters are not clobbered
  // just for opening the browser), then every further click steps forward
  // and applies the selected slot live, blue or green. Long press:
  // - with the browser on screen: reset the selected slot to the factory
  //   defaults (blue again, and those defaults are what gets applied);
  // - without the browser: save the current parameters into the first
  //   free slot (lowest index first); if all 8 are occupied, show the
  //   "full" message instead and do nothing else.
  ButtonEvent buttonBEvent = buttonUpdate(BUTTON_B_PIN);
  if (buttonBEvent != BUTTON_EVENT_NONE)
    handleButtonBEvent(buttonBEvent);

  // Hide the browser after the usual 3 s of inactivity (no click, no
  // save). The selection and visibility are independent of the param HUD.
  if (presetBrowserVisible && millis() - presetBrowserShownAt >= PARAM_HUD_DURATION_MS)
    presetBrowserVisible = false;

  // Encoder B (rotation) browses the user preset slots: the first detent
  // opens the browser on the active slot WITHOUT applying it (the current
  // parameters are not clobbered just for opening the browser), then every
  // detent steps forward/backward through the 8 slots (wrapping) and
  // applies the selected one live, blue (factory defaults) or green. The
  // save/reset long press is unchanged (see handleButtonBEvent()).
  if (encoderBDelta != 0)
  {
    if (presetBrowserVisible)
    {
      // +delta with wraparound in BOTH directions (the browser is a loop).
      presetBrowserIndex = ((presetBrowserIndex + encoderBDelta) % PRESET_SLOT_COUNT
                            + PRESET_SLOT_COUNT) % PRESET_SLOT_COUNT;
      applyPresetSlot(presetBrowserIndex);
    }
    else
    {
      presetBrowserIndex = settings.activeSlot;
    }

    presetBrowserVisible = true;
    presetBrowserShownAt = millis();
  }

  // Fader → brightness: re-apply only on a genuine wiper move (beyond the
  // deadband around the last applied position), never on ADC jitter.
  int faderRaw = faderReadRaw();
  if (!faderApplied || abs(faderRaw - appliedFaderRaw) > FADER_DEADBAND)
  {
    appliedFaderRaw = faderRaw;
    faderApplied = true;

    int brightness = map(constrain(faderRaw, FADER_RAW_MIN, FADER_RAW_MAX),
                         FADER_RAW_MIN, FADER_RAW_MAX,
                         FADER_BRIGHTNESS_MIN, FADER_BRIGHTNESS_MAX);
    ledEffectsSetBrightness(brightness);
  }

  captureSamples();
  removeDC();
  computeBands();

  // One visual per PresetMode; the HUD overwrites the first columns after
  // the effect, so the dispatch must come before it. While the "full"
  // message timer runs, the scrolling text takes over the whole matrix
  // instead (nothing else is drawn during those 3 s).
  if (millis() - pleinMessageShownAt < PARAM_HUD_DURATION_MS)
  {
    effectScrollingText("PLEIN", CRGB::Red);
    ledEffectsShow();

    uint16_t frameDelayMs = FRAME_DELAY_LEVELS_MS[animSpeedLevel];
    if (frameDelayMs > 0)
      delay(frameDelayMs);
    return;
  }

  switch (presetMode)
  {
  case PRESET_SYMMETRIC_BARS:
    effectSymmetricBars(bands);
    break;
  case PRESET_BARS_INVERTED:
    effectBarsInverted(bands);
    break;
  case PRESET_BARS_HOPPERS:
    effectBarsHoppers(bands);
    break;
  case PRESET_SPECTRUM_BARS:
  default:
    effectSpectrumBars(bands);
    break;
  }

  // The browser column takes priority over the param HUD when both are
  // active (both draw over the same first columns): while choosing a
  // preset, the parameter indicator gives way.
  bool presetBrowserOnScreen = presetBrowserVisible &&
                               millis() - presetBrowserShownAt < PARAM_HUD_DURATION_MS;
  bool paramHudVisible = paramHudTriggered &&
                         millis() - paramHudShownAt < PARAM_HUD_DURATION_MS;

  if (presetBrowserOnScreen)
  {
    CRGB slotColors[PRESET_SLOT_COUNT];
    for (int slot = 0; slot < PRESET_SLOT_COUNT; slot++)
      slotColors[slot] = browserCellColor(slot);
    effectPresetBrowserHud(slotColors, presetBrowserIndex);
  }
  else if (paramHudVisible)
  {
    if (potMode == POT_MODE_HUE_ROTATION)
    {
      // Single pixel rather than a filled bar, in the actual hue being
      // selected, so the color choice reads directly off the indicator.
      // Bucketed (not map()) so the top bucket is reachable even though
      // baseHue advances by steps of 4 and never lands on exactly 255.
      int barLevel = (baseHue * MATRIX_HEIGHT) / 256;
      effectParamHud((int)potMode, barLevel, CHSV(baseHue, saturation, 255), false);
    }
    else
    {
      // Palette doesn't have a displayable value yet: -1 leaves the value
      // column off for that mode.
      int barLevel = -1;
      if (potMode == POT_MODE_MIC_SENSITIVITY)
        barLevel = micSensitivityLevel;
      else if (potMode == POT_MODE_ANIM_SPEED)
        barLevel = animSpeedLevel;
      else if (potMode == POT_MODE_SATURATION)
        // Bucketed, same reasoning as baseHue above.
        barLevel = (saturation * MATRIX_HEIGHT) / 256;
      else if (potMode == POT_MODE_EFFECT)
        barLevel = (int)presetMode;

      // EFFECT: single marker LED rather than a filled bar (only 4
      // gallery values, nothing to fill).
      effectParamHud((int)potMode, barLevel, CRGB::Violet,
                     potMode != POT_MODE_EFFECT);
    }
  }

  ledEffectsShow();

  uint16_t frameDelayMs = FRAME_DELAY_LEVELS_MS[animSpeedLevel];
  // Poll the buttons DURING the frame delay rather than blind-waiting: at
  // the slowest speed the delay is 100 ms, and a short click landing
  // entirely inside it would be missed by a button polled once per loop.
  // The events are queued and handled at the top of the next frame.
  if (frameDelayMs > 0)
  {
    unsigned long frameEnd = millis() + frameDelayMs;
    while (millis() < frameEnd)
    {
      if (buttonPressed(BUTTON_A_PIN))
        pendingAPresses++;
      ButtonEvent queuedEvent = buttonUpdate(BUTTON_B_PIN);
      if (queuedEvent != BUTTON_EVENT_NONE && pendingBCount < MAX_PENDING_B)
        pendingBEvents[pendingBCount++] = queuedEvent;
      delay(2);
    }
  }
}
