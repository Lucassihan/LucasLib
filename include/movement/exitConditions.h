#pragma once
#include "vex.h"
#include "odometry.h"
#include "coreConfigs.h"
#include "pid.h"

struct LateralExitCondition {
    double t   = 5000;
    double v   = 1 ;
    double d   = -1;

    double settleWithin = 6;
};

struct TurnExitCondition {
    double t = 5000;
    double v = 0.1;
    double d = -1;

    double settleWithin = 10;
};

bool checkLateralExit(LateralExitCondition& ec, double startTime,
                      bool hasPointTarget = true);

bool checkTurnExit(TurnExitCondition& ec, double startTime);
