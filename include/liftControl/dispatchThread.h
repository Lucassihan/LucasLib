#pragma once

#include "main.h"
#include "exitConditions.h"
#include "odometry.h"
#include "pid.h"
#include "controlThread.h"

//lift presets
extern double lLow;

extern double leaveTarget;

extern bool recalibrateSpit;

extern bool finished;

extern double openForce;
extern double holdForce;

extern double lLow;
extern double lHigh;
extern double lPickup;
extern double lPinLow;
extern double lPinHigh;
extern double lCup;

extern double openForce;
extern double holdForce;

void waitUntilFinished();

enum LiftState {
    Idle,

    DownHigh,
    DownLow,
    Out,
    PinModeLow,
    PinModeHigh,
    Pickup,
    Recalibrate,
    ZiptieMech,
    PickupClose
};

extern enum LiftState liftTargetState;
extern enum LiftState liftCurrentState;
//hands the state to liftDispatchTask. wait = true blocks until that action reports finished.
void liftAction(enum LiftState state, bool wait = false);

int liftControlTask();
int liftDispatchTask();
