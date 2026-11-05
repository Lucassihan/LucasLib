#pragma once

#include "vex.h"
#include <cstdio>
#include <string>

using namespace vex;

// ---- Auton tracking ----

extern std::string currentAuton;
extern bool didAuton;
extern int  autonIndex;

// ---- Mechanism motors ----

extern motor_group liftMotors;
extern motor clawMotor;
extern motor toggle;

// ---- Mechanism sensors ----

extern optical  OtwColorSensor;
extern distance autoClampSensor;

// ---- Runtime state ----

extern bool printingDistances;
extern bool intaking;

// exampleAuton calls this but nothing defines it; the build links only because nothing calls exampleAuton.
void scoreFcn();
extern void stop();

// ---- Background tasks ----

int controllerScreenTask();
int brainScreenTaskFcn();

// ---- Lifecycle ----

extern competition Competition;

void initialize();
void autonomous();
void driver();
