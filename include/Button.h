#pragma once

// Call every frame for a button wired between `pin` and GND (pin set to
// INPUT_PULLUP). Returns true exactly once at the moment of the press
// (falling edge), with software debouncing, even if the button stays held
// down for several frames in a row.
bool buttonPressed(int pin);

// Events produced by buttonUpdate(): a click shorter than the long-press
// threshold fires as SHORT at release; a hold reaching the threshold fires
// as LONG once, while still held down (so the UI reacts without waiting
// for the release, and no SHORT follows on release).
enum ButtonEvent
{
  BUTTON_EVENT_NONE,
  BUTTON_EVENT_SHORT_PRESS,
  BUTTON_EVENT_LONG_PRESS
};

// Call every frame instead of buttonPressed() when the button must
// distinguish a short click from a long hold. The long-press threshold is
// fixed at 1 s (LONG_PRESS_MS below).
ButtonEvent buttonUpdate(int pin);
