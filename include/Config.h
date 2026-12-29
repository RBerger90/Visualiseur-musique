#pragma once

// LED matrix dimensions: one column per audio frequency band, each column
// made up of MATRIX_HEIGHT LEDs stacked vertically.
const int MATRIX_WIDTH = 24;
const int MATRIX_HEIGHT = 8;// Number of user-saveable preset slots (the browser column shows one cell
// per slot, top to bottom). Lives here (not Settings.h): LedEffects.h uses
// it in effectPresetBrowserHud's signature, and Settings.h already
// includes LedEffects.h, so a definition there would be a circular
// dependency.
const int PRESET_SLOT_COUNT = 16;
