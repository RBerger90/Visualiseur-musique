#include "Button.h"
#include <Arduino.h>

namespace
{
  const unsigned long DEBOUNCE_MS = 30;
  // Hold duration distinguishing a long press from a short click. The long
  // event fires as soon as the hold reaches this (no need to release), the
  // short event only fires at release when the hold stayed under it.
  const unsigned long LONG_PRESS_MS = 1000;
  const int MAX_BUTTONS = 4;

  struct ButtonState
  {
    int pin = -1;
    int lastReading = HIGH;
    int stableState = HIGH;
    unsigned long lastChangeTime = 0;
    // Tracking for buttonUpdate() only: whether a press is currently being
    // timed, when it started, and whether the long-press event already
    // fired for this press.
    bool timingPress = false;
    unsigned long pressedAtMs = 0;
    bool longFired = false;
  };

  ButtonState states[MAX_BUTTONS];

  // One pin per button is enough here (no multiplexing), so a small
  // linearly-scanned array is plenty.
  ButtonState &stateFor(int pin)
  {
    for (int i = 0; i < MAX_BUTTONS; i++)
    {
      if (states[i].pin == pin)
        return states[i];

      if (states[i].pin == -1)
      {
        states[i].pin = pin;
        states[i].lastReading = digitalRead(pin);
        states[i].stableState = states[i].lastReading;
        return states[i];
      }
    }

    return states[MAX_BUTTONS - 1];
  }

  // Shared debouncing: true once the debounced level CHANGED this frame
  // (stableState already updated), false when the level is unchanged.
  bool debouncedLevelChanged(ButtonState &state, int reading)
  {
    if (reading != state.lastReading)
      state.lastChangeTime = millis();
    state.lastReading = reading;

    if (millis() - state.lastChangeTime <= DEBOUNCE_MS || reading == state.stableState)
      return false;
    state.stableState = reading;
    return true;
  }
}

bool buttonPressed(int pin)
{
  ButtonState &state = stateFor(pin);
  int reading = digitalRead(pin);

  if (reading != state.lastReading)
    state.lastChangeTime = millis();
  state.lastReading = reading;

  if (millis() - state.lastChangeTime > DEBOUNCE_MS && reading != state.stableState)
  {
    state.stableState = reading;
    return state.stableState == LOW;
  }

  return false;
}

ButtonEvent buttonUpdate(int pin)
{
  ButtonState &state = stateFor(pin);
  int reading = digitalRead(pin);

  if (state.stableState == LOW)
  {
    // Press in progress (whether or not the level just changed): arm the
    // window on the first stable LOW, then fire the long event exactly
    // once at the threshold, while still held.
    if (!state.timingPress)
    {
      state.timingPress = true;
      state.pressedAtMs = millis();
      state.longFired = false;
    }
    if (!state.longFired && millis() - state.pressedAtMs >= LONG_PRESS_MS)
    {
      state.longFired = true;
      return BUTTON_EVENT_LONG_PRESS;
    }
    debouncedLevelChanged(state, reading);
    return BUTTON_EVENT_NONE;
  }

  if (debouncedLevelChanged(state, reading))
    return BUTTON_EVENT_NONE; // just went LOW, armed above next frame

  // Released (stable HIGH): a short click only if the long event never
  // fired for this press (otherwise the long was already acted upon, the
  // release is just the end of the hold).
  if (state.timingPress)
  {
    state.timingPress = false;
    if (!state.longFired && millis() - state.pressedAtMs < LONG_PRESS_MS)
      return BUTTON_EVENT_SHORT_PRESS;
  }
  return BUTTON_EVENT_NONE;
}
