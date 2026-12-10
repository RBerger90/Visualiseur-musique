#pragma once

#include "LedEffects.h" // PaletteMode

// Parameter values that must survive a power cut. There is no clean
// shutdown event on this device (unplugging it IS the off switch), so the
// state is written to NVS flash a couple of seconds after the last change,
// not at power-off time. NVS survives a limited number of erase cycles per
// entry, hence the deferred write: committing on every encoder detent
// would wear the flash out in a single evening of parameter tweaking.
struct PersistedSettings
{
  // Index into the PresetMode enum (defined in main.cpp, kept there per
  // the gallery convention). Stored as the raw enum value: a value >= the
  // enum count can only come from a firmware change, the dispatch switch
  // falls back to the default preset for it.
  uint8_t presetMode;
  int micSensitivityLevel;
  int animSpeedLevel;
  PaletteMode colorPalette;
  uint8_t baseHue;
  uint8_t saturation;
};

// Reads the last saved values into *settings. Fields absent from flash
// (first boot after flashing, or a field added in a later firmware)
// keep the value the struct was initialized with: pass in a struct that
// holds the defaults.
void settingsLoad(PersistedSettings *settings);

// Call once per loop() with the current values: commits them to flash
// once a change was marked and nothing has moved since (every new change
// re-arms the timer, so a continuous tweaking session writes nothing
// until it settles).
void settingsUpdate(const PersistedSettings &settings);

// Flags the current values as needing a save (call after any change).
void settingsMarkDirty();
