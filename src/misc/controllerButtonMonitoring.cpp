#include "misc/controllerButtonMonitoring.h"
#include "coreConfigs.h"

using namespace vex;

ButtonState l1, l2, r1, r2;
ButtonState upArrow, downArrow, leftArrow, rightArrow;
ButtonState a, b, x, y;

bool noButtonPressed = true;

//Array of all tracked buttons. Order doesn't matter for correctness, but the order here
//determines which button "wins" the pressedFirst claim when two are pressed on the same cycle.
static ButtonState* allButtons[] = {
    &l1, &l2, &r1, &r2,
    &upArrow, &downArrow, &leftArrow, &rightArrow,
    &a, &b, &x, &y
};
static const int N = sizeof(allButtons) / sizeof(allButtons[0]);

//Lazy binding: hook each ButtonState to the underlying VEX controller button on first call.
static void ensureBindings() {
    if (l1._btn != nullptr) {
        return;
    }
    l1._btn = &Controller.ButtonL1;
    l2._btn = &Controller.ButtonL2;
    r1._btn = &Controller.ButtonR1;
    r2._btn = &Controller.ButtonR2;
    upArrow._btn = &Controller.ButtonUp;
    downArrow._btn = &Controller.ButtonDown;
    leftArrow._btn = &Controller.ButtonLeft;
    rightArrow._btn = &Controller.ButtonRight;
    a._btn = &Controller.ButtonA;
    b._btn = &Controller.ButtonB;
    x._btn = &Controller.ButtonX;
    y._btn = &Controller.ButtonY;
}

void controllerButtonMonitoringFcn() {
    ensureBindings();

    static uint32_t lastTickTime = vex::timer::system();
    uint32_t now = vex::timer::system();
    uint32_t dt = now - lastTickTime;

    //Clamp dt to handle the case where this function wasn't called for a while
    //(e.g. during autonomous). Otherwise the first tick after a gap dumps the whole
    //elapsed period into heldFor for whatever happens to be pressed.
    if (dt > 50) {
        dt = 50;
    }

    //Pass 1: read raw current state for every button.
    for (int i = 0; i < N; i++) {
        allButtons[i]->pressing = allButtons[i]->_btn->pressing();
    }

    //Pass 2: per-button derived state.
    bool anyPressed = false;
    for (int i = 0; i < N; i++) {
        ButtonState& s = *allButtons[i];

        //Edges
        s.newPress = (s.pressing && !s._prev);
        s.justReleased = (!s.pressing && s._prev);

        //Tap vs Hold classification + pressTime snapshot — all on the release edge.
        //Capture BEFORE the heldFor reset below so we still have the duration.
        s.wasTapped = false;
        s.wasHeld = false;
        if (s.justReleased) {
            s.pressTime = s.heldFor;
            if (s.heldFor < s.tapTime) {
                s.wasTapped = true;
            } else {
                s.wasHeld = true;
            }
        } else {
            s.pressTime = 0;
        }

        //Double tap. The press that fires it can't arm another on its release,
        //so a triple tap is one doubleTapped plus a fresh first tap.
        s.doubleTapped = s.newPress && s._canArm && now - s._tapReleasedAt < s.doubleTapTime;
        if (s.newPress) {
            s._canArm = !s.doubleTapped;
        }
        if (s.wasTapped && s._canArm) {
            s._tapReleasedAt = now;
        }

        //heldFor: accumulate while held, reset on release.
        if (s.pressing) {
            s.heldFor += dt;
        } else {
            s.heldFor = 0;
        }

        //User-controlled exhausted flag auto-resets on release.
        if (s.justReleased) {
            s.exhausted = false;
        }

        if (s.pressing) {
            anyPressed = true;
        }
    }

    //Pass 3: combo classification (needs cross-button visibility).
    //On a button's rising edge, it's a combo if any OTHER button is currently
    //marked pressedFirst. The classification stays until release.
    for (int i = 0; i < N; i++) {
        ButtonState& s = *allButtons[i];

        if (s.newPress) {
            bool combo = false;
            for (int j = 0; j < N; j++) {
                if (j == i) {
                    continue;
                }
                if (allButtons[j]->pressedFirst) {
                    combo = true;
                    break;
                }
            }
            s.pressedFirst = !combo;
            s.pressedSecond = combo;
        }

        if (!s.pressing) {
            s.pressedFirst = false;
            s.pressedSecond = false;
        }
    }

    noButtonPressed = !anyPressed;

    //Pass 4: stash current state for next-cycle edge detection.
    for (int i = 0; i < N; i++) {
        allButtons[i]->_prev = allButtons[i]->pressing;
    }

    lastTickTime = now;
}
