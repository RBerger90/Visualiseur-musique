#include "Settings.h"
#include <Preferences.h>

namespace
{
  // NVS namespace holding the saved settings ("settings" partition of the
  // ESP32 flash). Opened read-write: on a fresh flash it doesn't exist
  // yet, and a read-only open of a missing namespace would make every
  // later read return 0 instead of the requested defaults.
  Preferences prefs;

  bool dirty = false;
  unsigned long dirtySinceMs = 0;

  // Power-off can land anywhere in between, so this is a compromise
  // between losing the very last gesture (longer delay) and flash wear
  // (shorter). 2 s: invisible in practice, at most one write per gesture.
  const unsigned long COMMIT_DELAY_MS = 2000;

  const char *KEY_PRESET = "preset";
  const char *KEY_ACTIVE_SLOT = "activeSlot";
  const char *KEY_MIC_SENSITIVITY = "micSens";
  const char *KEY_ANIM_SPEED = "animSpeed";
  const char *KEY_PALETTE = "palette";
  const char *KEY_HUE = "hue";
  const char *KEY_SATURATION = "sat";

  // All slots in one blob (one putBytes per save instead of 8*7 UChar
  // keys): a single flash transaction, and adding a field to
  // PresetSlotData only means invalidating the blob once.
  const char *KEY_PRESET_SLOTS = "presetSlots";
}

// Every scalar fits in a byte (levels are small indexes, hue/saturation are
// 0-255), so everything is stored as UChar: one uniform key type, and the
// callers validate the loaded values against their own tables anyway.
void settingsLoad(PersistedSettings *settings)
{
  prefs.begin("settings", false);

  settings->presetMode = prefs.getUChar(KEY_PRESET, settings->presetMode);
  settings->activeSlot = prefs.getUChar(KEY_ACTIVE_SLOT, settings->activeSlot);
  settings->micSensitivityLevel = prefs.getUChar(KEY_MIC_SENSITIVITY, (uint8_t)settings->micSensitivityLevel);
  settings->animSpeedLevel = prefs.getUChar(KEY_ANIM_SPEED, (uint8_t)settings->animSpeedLevel);
  settings->colorPalette = (PaletteMode)prefs.getUChar(KEY_PALETTE, (uint8_t)settings->colorPalette);
  settings->baseHue = prefs.getUChar(KEY_HUE, settings->baseHue);
  settings->saturation = prefs.getUChar(KEY_SATURATION, settings->saturation);

  prefs.end();
}

bool settingsLoadSlots(PresetSlotData *slots)
{
  prefs.begin("settings", false);

  size_t blobSize = PRESET_SLOT_COUNT * sizeof(PresetSlotData);
  size_t read = prefs.getBytes(KEY_PRESET_SLOTS, slots, blobSize);
  prefs.end();

  if (read == blobSize)
    return true;

  // Legacy blob from the 8-slot firmware (8 structs, exactly half the
  // current size): load it into the first 8 slots and rewrite the blob at
  // the new size right away, so presets saved before the extension
  // survive the update and the legacy size is not read again.
  if (read == blobSize / 2)
  {
    settingsSaveSlots(slots);
    return true;
  }

  // Missing or shorter blob (firmware change): report "no saved slots"
  // rather than trusting a partially-filled array.
  return false;
}

void settingsSaveSlots(const PresetSlotData *slots)
{
  prefs.begin("settings", false);
  prefs.putBytes(KEY_PRESET_SLOTS, slots, PRESET_SLOT_COUNT * sizeof(PresetSlotData));
  prefs.end();
}

void settingsMarkDirty()
{
  // Every change re-arms the timer: the commit lands COMMIT_DELAY_MS after
  // the LAST change, not the first one.
  dirty = true;
  dirtySinceMs = millis();
}

void settingsUpdate(const PersistedSettings &settings)
{
  if (!dirty || millis() - dirtySinceMs < COMMIT_DELAY_MS)
    return;

  prefs.begin("settings", false);
  prefs.putUChar(KEY_PRESET, (uint8_t)settings.presetMode);
  prefs.putUChar(KEY_ACTIVE_SLOT, settings.activeSlot);
  prefs.putUChar(KEY_MIC_SENSITIVITY, (uint8_t)settings.micSensitivityLevel);
  prefs.putUChar(KEY_ANIM_SPEED, (uint8_t)settings.animSpeedLevel);
  prefs.putUChar(KEY_PALETTE, (uint8_t)settings.colorPalette);
  prefs.putUChar(KEY_HUE, settings.baseHue);
  prefs.putUChar(KEY_SATURATION, settings.saturation);
  prefs.end();

  dirty = false;
}
