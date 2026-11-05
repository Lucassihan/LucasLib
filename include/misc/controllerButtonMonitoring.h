#pragma once
#include "vex.h"

//Per-button state. Every controller button (no joysticks) gets one of these.
struct ButtonState {
    uint32_t tapTime = 250;        //ms threshold: released under it sets wasTapped, over it sets wasHeld
    uint32_t doubleTapTime = 250;  //ms threshold: a press this soon after a tap's release sets doubleTapped

    bool pressing = false;         //true while the button is currently pressed

    //--- One-cycle edge events ---
    bool newPress = false;         //rising edge of a press
    bool justReleased = false;     //falling edge of a release
    bool wasTapped = false;        //released after less than tapTime
    bool wasHeld = false;          //released after tapTime or more
    bool doubleTapped = false;     //rising edge of a press within doubleTapTime of a tap's release

    uint32_t heldFor = 0;          //ms accumulated while pressed; resets to 0 on release
    uint32_t pressTime = 0;        //total hold duration, valid for one cycle alongside justReleased, else 0

    //--- Combo classification, set on the rising edge and stable until release ---
    bool pressedFirst = false;     //this button was the FIRST of any held combination
    bool pressedSecond = false;    //pressed while another was already held

    bool exhausted = false;        //set in user code to mark a press consumed; auto-resets on release

    //--- Internal ---
    const vex::controller::button* _btn = nullptr; //link to underlying VEX button
    bool _prev = false;                      //previous-cycle pressing
    uint32_t _tapReleasedAt = 0;             //system ms of the last tap release that can start a double tap
    bool _canArm = false;                    //false during the press that fired doubleTapped
};

//The 12 controller buttons (no joysticks).
extern ButtonState l1, l2, r1, r2;
extern ButtonState upArrow, downArrow, leftArrow, rightArrow;
extern ButtonState a, b, x, y;

//True when none of the 12 tracked buttons are currently pressed.
extern bool noButtonPressed;

//Call every cycle in the driver-control loop to refresh all button states.
void controllerButtonMonitoringFcn();
