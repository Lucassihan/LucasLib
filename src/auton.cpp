#include "auton.h"
#include "exitConditions.h"
#include "movement.h"
#include "movementUtils.h"
#include "coreConfigs.h"
#include "misc/util.h"
#include "debugger/debugger.h"
#include "ramsete/ramsete.h"
#include "pid.h"
#include "main.h"
#include "scheduler.h"
#include "liftControl/dispatchThread.h"

#include <cmath>
#include <ios>

//Declare PID constants
void initializePIDConstants() {
  //TurnPID
  turnPID.maxOutput = 100;
  turnPID.setProfile(normal);
  turnPID.addStep(60, 0.5, 0.05, 29);
  turnPID.addStep(120, 0.5, 0.05, 39);
  turnPID.addStep(180, 0.5, 0.05, 40);
  turnPID.setIntegralSettings(3, 5);

  //SwingPID
  swingPID.maxOutput = 12;
  swingPID.setProfile(normal);
  swingPID.addStep(999999, 0.5, 0.01, 35);
  swingPID.setIntegralSettings(10, 3);

  //DrivePID
  drivePID.maxOutput = 12;
  drivePID.setProfile(normal);
  drivePID.addStep(99999, 1, 0.1, 80);
  drivePID.setIntegralSettings(5, 3);

  //HeadingPID
  headingPID.maxOutput = 12;
  headingPID.setProfile(normal);
  headingPID.addStep(999999, 0.5, 0.01, 35);
  headingPID.setIntegralSettings(2, 3);
}

void initializeLiftPIDConstants() {
  //LiftPID
  liftPID.setProfile(normal);
  liftPID.addStep(999999, 12, 1, 0);
  liftPID.setIntegralSettings(2, 12);
}

void autonSettings() {
  initializePIDConstants(); //This is required, since we need to make sure pid.cpp gets our constants
  setRamseteSettings();                    //the law's gains + the chassis limits
  initializeVelocityControllerConstants(); //what each channel measures, and its gains

  lift.asyncControl = true;
}

double goalOffset = 24.0-18.94;
void goalReset(double goalX, double goalY) {
  double x = goalX - goalOffset * sin(TO_RAD(chassis.h));
  double y = goalY - goalOffset * cos(TO_RAD(chassis.h));
  chassis.setPos(x, y, chassis.h);
}

double crossX;
double crossY;
bool doneGrabbing;

double upTarget;
void scheduleGrab(double x, double y) {
  crossX = x;
  crossY = y;
  doneGrabbing = false;
  schedule([]{return crossed(crossX,crossY,7.5);}, []{
                                                                                                liftAction(PickupClose);
                                                                                                delay(100);
                                                                                                doneGrabbing = true;
                                                                                                });
}

bool finishedMovingDown = false;
void score() {
  finishedMovingDown = false;
  schedule([]{return true;}, []{
                                                                                                   liftAction(Out);
                                                                                                   liftPID.minOutput = 8;
                                                                                                  //  liftPID.maxOutput = 8;
                                                                                                   lift.move(lift.currentHeight - 5);
                                                                                                   delay(300);
                                                                                                   liftPID.minOutput = 0;
                                                                                                   lift.move(lift.currentHeight);
                                                                                                   clawMotor.spin(reverse, openForce, volt);
                                                                                                   delay(50);
                                                                                                   finishedMovingDown = true;
                                                                                                  });
}

// Positive offsetBy pulls the point back toward the robot; negative pushes it past the target.
double offsetX(double targetX, double targetY, double offsetBy) {
  double dist = hypot(targetX - chassis.x, targetY - chassis.y);
  if (dist == 0) return targetX;
  return targetX - offsetBy * (targetX - chassis.x) / dist;
}

double offsetY(double targetX, double targetY, double offsetBy) {
  double dist = hypot(targetX - chassis.x, targetY - chassis.y);
  if (dist == 0) return targetY;
  return targetY - offsetBy * (targetY - chassis.y) / dist;
}

LateralExitCondition lGrab = {.v = 1, .d = -1};
LateralExitCondition lGoal = {.v = 1, .d = -1, .settleWithin = 6}; //.v = 1
TurnExitCondition tP = {.v = 0.01, .d = -1};
TurnExitCondition tF = {.v = -1, .d = 90};

void moveToCup(double x, double y, bool face = true) {
  double ogBState = backward;
  backward = false;

  liftAction(Pickup);
  if (face) facePoint(x, y, {.d = 10});
  drivePID.maxOutput = 10;
  drivePID.targetOffset = -7.1;
  scheduleGrab(x,y);
  moveTo(x,y,lGrab);
  while (not doneGrabbing) delay(10);
  drivePID.maxOutput = 12;

  backward = ogBState;
}

void moveToScore(double x, double y, bool face = true) {
  double ogBState = backward;
  backward = false;
  finishedMovingDown = false;

  if (face) facePoint(x,y,tF);
  drivePID.targetOffset = -6;
  drivePID.minOutput = 0;
  moveTo(x,y, lGoal);
  score();
  drivePID.minOutput = 0;
  voldrive(9);
  
  while(not finishedMovingDown) delay(10);
  goalReset(x,y);

  backward = ogBState;
}

void setup() {
  face(180);
  drivePID.maxOutput = 6;
  driveForward(12, {}, 180);
  drivePID.maxOutput = 12;
  delay(500);
}

void intake(double volts = 12) {
  clawMotor.spin(forward, volts, volt);
}

void coastD() {
  leftDrive.stop(coast);
  rightDrive.stop(coast);
  delay(999999);
}

LateralExitCondition lToggle = {.v = 0.5, .d = -1, .settleWithin = 3};

void toggleSequence() {
  voldrive(-6);
  toggle.spin(forward, 12, volt);
  delay(500);
  toggle.stop(coast);
}

void exampleAuto() {
  autonSettings();
  chassis.setPos(0,-60,180);

}

void exampleAuton() {
  debugger::start("exampleAuton");
  autonSettings();
  chassis.setPos(0,-48,0);

  debugger::stop();
}

void grabPin() {
  intake();
  lift.move(9);
  toggleSequence();

  //VERSION 1/////////////////////////////////////////
  headingPID.maxOutput = 8;
  moveToScore(24,-48, false);
  clawMotor.spin(reverse, 12, volt); ////////////////////////////////////
  goalReset(24,-48);

  //VERSION 2/////////////////////////////////////////
  // liftAction(Idle);
  // backward = false;
  // headingPID.maxOutput = 8;
  // moveTo(24,-48, {lGoal});
  // voldrive(-6);
  // lift.move(3);
  // while (lift.error > 2) delay(10);
  // intake(-12);
  // delay(100);

  headingPID.maxOutput = 12;

  backward = true;
  drivePID.maxOutput = 6;
  moveTo(13, -53, {.v = 0.5});
  drivePID.maxOutput = 12;

  backward = false;
  liftAction(Idle);
  lift.move(5);
  intake(12);
  facePoint(24, -63);
  drivePID.targetOffset = -6.5;
  moveTo(24,-63, {.v = 0.5, .settleWithin = 2});

  swingPID.minOutput = 0;
  swingOnRight(180, {.d = 30});
  swingPID.minOutput = 0;

  // drivePID.minOutput = 1;
  driveForward(6, {.t = 400}, 180);

}

void elim() {
  debugger::start("elim");
  autonSettings();
  chassis.setPos(0,-48-14,0);

  lift.asyncControl = true;
  
  grabPin();

  //SCORE WALL CUP
  liftAction(Out);
  lift.move(15);
  backward = true;
  drivePID.minOutput = 3;
  moveTo(0,-50, {.d = 2});
  moveToScore(24, -50, false);
  goalReset(24,-48);

  //SCORE FIRST CUP
  headingPID.maxOutput = 7;
  driveBackward(10, {.v = 0.5}, 90);
  headingPID.maxOutput = 12;

  leaveTarget = 20;
  moveToCup(24,-24, false);
  delay(250);
  drivePID.maxOutput = 8;
  moveToScore(24,-48, true);

  //SCORE SECOND CUP
  headingPID.maxOutput = 7;
  driveBackward(10, {.v = 0.5}, 180);
  headingPID.maxOutput = 12;

  leaveTarget = 28;
  moveToCup(48,-48, false);
  delay(500);
  drivePID.maxOutput = 3;
  moveToScore(24,-48, false);

  debugger::stop();
}

void sawp() {
  debugger::start("sawp");
  autonSettings();
  chassis.setPos(0,-48-14,0);

  lift.asyncControl = true;

  // liftAction(Recalibrate,true);

  grabPin();

  ///////////////////////////////////////////

  //SCORE WALL CUP
  liftAction(Out);
  lift.move(16);
  backward = true;
  drivePID.minOutput = 3;
  moveTo(-3,-49, {.d = 1});
  drivePID.maxOutput = 7;
  moveToScore(-24, -49, true);
  goalReset(-24,-48);
  drivePID.maxOutput = 12;

  //SCORE FIRST CUP
  backward = true;
  schedule([]{return true;}, []{delay(800), clawMotor.spin(forward, 12, volt);});
  moveTo(8,-48, {.v = 0.5});

  backward = false;
  // facePoint(24,-24, {.d = 10}); ///////////////////////////////////////////
  clawMotor.spin(reverse, 12,volt); /////////////////////////////////////
  leaveTarget = 15;
  moveToCup(24,-24, false);
  drivePID.maxOutput = 12;
  moveToScore(24,-48, false);
  voldrive(12);
  delay(100);
  goalReset(24, -48);

  //SCORE SECOND CUP
  headingPID.maxOutput = 7;
  driveBackward(10, {.v = 0.5}, 180);
  headingPID.maxOutput = 12;

  leaveTarget = 20;
  moveToCup(48,-48, false);
  drivePID.maxOutput = 7;
  moveToScore(24,-48, false);
  coastD();

  debugger::stop();
}

bool toLoadExit() {
  return chassis.x > 60-6;
}

bool toGoalExit() {
  return chassis.x < 48+6;
}

 void cycleOnce(double leaveHeight) {
  goalReset(48,-24);
  clawMotor.spin(reverse, 12, volt);

  backward = true;
  ramsete.boomerangTo(60, -48, -90, 24, 12, 1, {}, {}, toLoadExit);
  backward = false;
  drivePID.targetOffset = -6;
  drivePID.maxOutput = 7;
  liftAction(DownLow);
  // facePoint(58, -72);/////////////
  // delay(10000000);/////////////////
  moveTo(57, -72, {.settleWithin = 16});
  delay(250);
  drivePID.maxOutput = 6;
  driveBackward(4, {.t = 500});
  liftAction(Idle);
  lift.move(leaveHeight);

  backward = true;
  ramsete.boomerangTo(48, -36, 90, 24, 12, 1, {}, {
    .maxVel = ramsete.maxVel, .maxAccel = ramsete.maxAccel * 0.25, .maxDecel = ramsete.maxAccel * 0.25}, toGoalExit);

  backward = false;
  drivePID.targetOffset = -6;

  drivePID.minOutput = 3;
  moveTo(47.5, -24);
  liftAction(Idle);
  lift.move(lift.target - 4);
  clawMotor.spin(reverse, 12, volt);

  drivePID.minOutput = 3;
  driveForward(12, {.t = 1000}, 0);
 }

 void cycle() {
  autonSettings();
  chassis.setPos(0,0,0);
  clawMotor.spin(reverse, 12, volt);
  lift.setPosition(0.5);
  cycleOnce(15);
  cycleOnce(15);
  cycleOnce(15);
  cycleOnce(15);
 }