#pragma once

#include "main.h"
#include "exitConditions.h"
#include "movementUtils.h"
#include "pid.h"
#include "liftControl/dispatchThread.h"

extern PID liftPID;
struct Lift {
    double target;
    double error;
    double output;
    double feedForwardTerm;
    double exitError;
    double currentHeight = 0.0;
    double lastHeight = 0;
    // double winchRadius = 7.5/8.0;
    double winchRadius = 10/8.878;
    double v = 0;            // in/s, updated each update()
    bool   settled = false;  // true once v has held 0 for 250ms
    double lastMovingTime = 0;
    double liftMax = 50;
    bool asyncControl;

    double kFeedForward = 1;

    void calculateHeight();
    void updateSettled();
    void update();
    void move(double targetHeight);
    void move(double targetHeight, double minOutput);   // minOutput stays on liftPID after the move
    void waitUntil(double errorLessThan);
    void setPosition(double height);
};

extern Lift lift;