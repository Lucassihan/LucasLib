#pragma once

#include "vex.h"

using namespace vex;

// Read the controller sticks and write voltages to leftDrive/rightDrive.
void arcadeDriveFcn(double turnImportance,          // 0.2 on omnis, 0.13 on grips
                    double maxSlew,                 // max forward % change per call
                    double kTurn, double kForward); // expo curves, 0: y=x, 1: y=x^3

// arcadeDriveFcn with turning on the left stick (Axis4) instead of the right.
void singleStickDriveFcn(double turnImportance, double maxSlew, double kTurn, double kForward);