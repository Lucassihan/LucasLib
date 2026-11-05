#pragma once

#include "exitConditions.h"
#include "blendSettings.h"
#include "odometry.h"
#include "pid.h"
#include "totalOutput.h"
#include "movementUtils.h"   // motion state, output pipeline, resolvers

// ---- Turn movements ----

void face(double heading,
          TurnExitCondition ec = {},
          int direction = 0, bool (*customExitCondition)() = nullptr);

void facePoint(double x, double y,
               TurnExitCondition ec = {},
               int direction = 0, bool (*customExitCondition)() = nullptr);

// Face a boomerang target's lead point (honors the global backward).
void facePoint(BoomParams bp,
               TurnExitCondition ec = {},
               int direction = 0, bool (*customExitCondition)() = nullptr);

void swingOnLeft(double heading,
                 TurnExitCondition ec = {},
                 double partiality = 0,
                 int direction = 0, bool (*customExitCondition)() = nullptr);

void swingOnRight(double heading,
                  TurnExitCondition ec = {},
                  double partiality = 0,
                  int direction = 0, bool (*customExitCondition)() = nullptr);

void swingOnLeftToPoint(double x, double y,
                        TurnExitCondition ec = {},
                        double partiality = 0,
                        int direction = 0, bool (*customExitCondition)() = nullptr);

void swingOnRightToPoint(double x, double y,
                         TurnExitCondition ec = {},
                         double partiality = 0,
                         int direction = 0, bool (*customExitCondition)() = nullptr);

// ---- Lateral movements ----

// distance is a POSITIVE magnitude in both — direction comes from which one you call, never from the global `backward`.
// heading is held with the NOSE either way; drivePID.targetOffset runs along the direction of travel, so + always overshoots past the target.
void driveForward(double distance,
                  LateralExitCondition ec = {},
                  double heading = chassis.h,
                  BlendSettings bs = {}, bool (*customExitCondition)() = nullptr);

void driveBackward(double distance,
                   LateralExitCondition ec = {},
                   double heading = chassis.h,
                   BlendSettings bs = {}, bool (*customExitCondition)() = nullptr);

void moveTo(double x, double y,
            LateralExitCondition ec = {},
            BlendSettings bs = {}, bool (*customExitCondition)() = nullptr);

void boomerangTo(BoomParams bp,
                 LateralExitCondition ec = {}, bool (*customExitCondition)() = nullptr);

void voldrive(double left, double right);
void voldrive(double volts);
