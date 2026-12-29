#pragma once

#include "LedEffects.h" // PaletteMode

// Snapshot of the full parameter set, as saved into one preset slot by a
// long press on button B. Stored in NVS as one blob (all slots together),
// with an "occupied" flag per slot: a fresh flash has no blob at all, and
// an all-zero snapshot is a perfectly valid preset, so emptiness must be
// explicit.
struct PresetSlotData
{
  bool occupied;
  uint8_t effect; // index into the PresetMode enum (defined in main.cpp)
  uint8_t palette;
  uint8_t hue;
  uint8_t saturation;
  uint8_t animSpeedLevel;
  uint8_t micSensitivityLevel;
};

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
  // Active user preset slot (0-7, what the browser HUD marks in red). Not
  // constrained against PRESET_SLOT_COUNT here: the caller validates it
  // against its own constant.
  uint8_t activeSlot;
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

// Reads the saved slot snapshots into *slots. Returns true when a blob
// existed (slots filled with the saved values); false when there is none
// yet (fresh flash: the caller's *slots values are left untouched, and an
// all-occupied=false state is expected from the caller's initialization).
bool settingsLoadSlots(PresetSlotData *slots);

// Writes the slot snapshots to flash immediately (unlike the deferred
// settings commit: a slot save happens on a deliberate long press, a
// couple of times per session at most, so there is no wear concern and no
// reason to risk losing it on a quick unplug).
void settingsSaveSlots(const PresetSlotData *slots);

// Call once per loop() with the current values: commits them to flash
// once a change was marked and nothing has moved since (every new change
// re-arms the timer, so a continuous tweaking session writes nothing
// until it settles).
void settingsUpdate(const PersistedSettings &settings);

// Flags the current values as needing a save (call after any change).
void settingsMarkDirty();
