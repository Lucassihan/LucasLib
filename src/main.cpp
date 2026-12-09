#include "main.h"
#include "auton.h"
#include "coreConfigs.h"
#include "autoReset/autoReset.h"
#include "misc/controllerButtonMonitoring.h"
#include "misc/driverControllers.h"
#include "misc/util.h"
#include "tasks.h"
#include "debugger/debugger.h"
#include "pid.h"
#include "scheduler.h"
#include "util/trajectoryUtils.h"
#include "v5_apitypes.h"
#include "velocityTuning.h"
#include "liftControl/controlThread.h"
#include "liftControl/dispatchThread.h"
#include "vex_controller.h"
#include "logos.h"

#include <cmath>
#include <cstdio>

std::string currentAuton;


// Intake
motor clawMotor = motor(PORT2, ratio18_1, true);
motor liftMotorL = motor(PORT14, ratio18_1, false);
motor liftMotorR = motor(PORT17, ratio18_1, true);
motor toggle = motor(PORT1, ratio18_1, true);
motor_group liftMotors = motor_group(liftMotorL, liftMotorR);

//Mag distance sensors
distance autoClampSensor = distance(PORT22);

bool intaking;
void intake() {
  intaking = true;
}

bool spitting;
void spit() {
  spitting = true;
}

void stop() {
  intaking = false;
  spitting = false;
}

bool display = true;
bool showingTemps = false;
int controllerScreenTask() {
  while (true) {
    if (display) {
      // velocityTuner.angular.display();
      float leftMotorTempAvg = (
        fl.temperature(celsius) +
        ml.temperature(celsius) +
        bl.temperature(celsius)
      ) / 3.0;

      float rightMotorTempAvg = (
        fr.temperature(celsius) +
        mr.temperature(celsius) +
        br.temperature(celsius)
      ) / 3.0;

      float chassisTempAvg = (leftMotorTempAvg + rightMotorTempAvg) / 2.0;

      Controller.Screen.clearScreen();

      Controller.Screen.setCursor(1, 1);
      Controller.Screen.print("X:%.3f", chassis.x);

      Controller.Screen.setCursor(2, 1);
      Controller.Screen.print("Y:%.3f", chassis.y);

      Controller.Screen.setCursor(3, 1);
      Controller.Screen.print("H:%.3f", chassis.h);

      if (showingTemps) {
        Controller.Screen.setCursor(1, 10);
        Controller.Screen.print("Chassis:%.0f", chassisTempAvg);

        Controller.Screen.setCursor(2, 10);
        Controller.Screen.print("Claw: %.0f C°", clawMotor.temperature(celsius));

        Controller.Screen.setCursor(3, 10);
        Controller.Screen.print("Lift: %.0f C°", liftMotors.temperature(celsius));

      } else {
        Controller.Screen.setCursor(1, 10);
        Controller.Screen.print("Chassis:%.0f", chassisTempAvg);

        Controller.Screen.setCursor(2, 10);
        Controller.Screen.print("Toggle: %.3f", wrapDegrees(toggle.position(degrees)));

        Controller.Screen.setCursor(3, 10);
        Controller.Screen.print("Lift: %.3f", lift.currentHeight);
      }
    } else {
      Controller.Screen.clearScreen();
      Controller.Screen.setCursor(1, 1);
      Controller.Screen.print("Calibrating IMU...");

      Controller.Screen.setCursor(2, 1);
      Controller.Screen.print("Do not move the robot!");
    }

    delay(500);
  }
  return 0;
}

bool printingDistances = true;
int logoIndex = 1;
int brainScreenTaskFcn() {
  Brain.Screen.setFont(mono20);

  while (true) {
    if (printingDistances) {
      Brain.Screen.printAt(5,   20, "D1: %.5f   ", DistSensor1.objectDistance(inches));
      Brain.Screen.printAt(350, 20, "D2: %.5f   ", DistSensor2.objectDistance(inches));
      Brain.Screen.printAt(5,  235, "D3: %.5f   ", DistSensor3.objectDistance(inches));
      Brain.Screen.printAt(350,235, "D4: %.5f   ", DistSensor4.objectDistance(inches));
    }

    if (logoIndex == 1) {
      drawRedLogo();
    }

    if (logoIndex == 2) {
      drawBlueLogo();
    }

    if (logoIndex == 3) {
      drawNeutralLogo();
    }

    delay(100);
  }
  return 0;
}

void initialize() {
  vexImuDataRateSet(IMU1.index(), 5);
  vexImuDataRateSet(IMU2.index(), 5);

  vexAbsEncDataRateSet(TX.index(), 5);
  vexAbsEncDataRateSet(TY.index(), 5);

  TY.resetPosition();
  TX.resetPosition();

  leftDrive.setStopping(brake);
  rightDrive.setStopping(brake);

  initializeLiftPIDConstants();

  startTasks();

  initializePIDConstants();

}

competition Competition;

bool didAuton = false;
int autonIndex = 3;

void autonomous() {
  didAuton = true;

  // Call your auton routine here, e.g. twoMidGoals();
  // redAuto();
  // blueAuto();
  // exampleAuton();
  // elim();
  // koreanChicken();
  // koreanChickenRAMSETE();
  // koreanChickenAlternate();
  // sawp();
  // elim();
  // oldSawp();
  cycle();

  while (Competition.isAutonomous()) {
    delay(20);
  }
}

void driver() {
  
  lift.asyncControl = true;

  bool justScored = true;

  bool resetTogglePos = false;
  double neutralTogglePos = 100 + 180;

  if (not didAuton) toggle.setPosition(0, degrees);

  while (true) {
    controllerButtonMonitoringFcn();
    arcadeDriveFcn(0.13, 12, 0, 0);

    if (didAuton) {
      liftCurrentState = Out;
      clawMotor.spin(reverse, 12,volt);
      didAuton = false;
    }

    if (not didAuton and rightArrow.newPress) {
      liftAction(Idle);
      lift.move(0);
    }

///////////////////////////////////////////////
//  | |         / _| |       (_)   | |     
//  | |     ___| |_| |_   ___ _  __| | ___ 
//  | |    / _ \  _| __| / __| |/ _` |/ _ \
//  | |___|  __/ | | |_  \__ \ | (_| |  __/
//  |______\___|_|  \__| |___/_|\__,_|\___|
///////////////////////////////////////////////

    bool backingUp = Controller.Axis3.position() < -5;
    bool pinMode = liftCurrentState == PinModeLow or liftCurrentState == PinModeHigh;

    if (l2.doubleTapped or pinMode) {
      liftAction(backingUp ? PinModeHigh : PinModeLow);
    } else if (l2.pressedFirst and l1.pressedSecond) {
      liftAction(Pickup);
    } else if (l2.newPress and liftCurrentState != Out or (l2.pressing and liftCurrentState != Out and liftCurrentState != Pickup)) {
      liftAction(backingUp ? DownHigh : DownLow);
    } else if (l2.newPress and liftCurrentState == Out) {
      liftAction(Pickup);
    } else if (liftCurrentState == DownLow and finished) {
      liftAction(DownHigh);
    }

    if (l1.newPress and r2.pressing) r2.exhausted = true;

    if (liftCurrentState == Out and l1.newPress) clawMotor.spin(reverse, openForce, volt); // JUST SCORED + TRUE;

    //TOGGLE CONTROL ////////////////////////////////////////////////////////////////////////////////
    if (not resetTogglePos) {
      if (l1.pressing) {
        toggle.spin(forward,12,volt);
      } else {
        toggle.stop(hold);
      }
    }
 
    if (a.newPress) {
      resetTogglePos = true;
      toggle.setPosition(wrapDegrees(toggle.position(degrees)),degrees);
      toggle.spinToPosition(neutralTogglePos, degrees, false);
      Controller.rumble(".");
    }

    if (resetTogglePos and fabs(toggle.position(degrees) - neutralTogglePos) < 2) {
      Controller.rumble(".");
      resetTogglePos = false;
    }
    /////////////////////////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////
//   _____  _       _     _         _     _      
//  |  __ \(_)     | |   | |       (_)   | |     
//  | |__) |_  __ _| |__ | |_   ___ _  __| | ___ 
//  |  _  /| |/ _` | '_ \| __| / __| |/ _` |/ _ \
//  | | \ \| | (_| | | | | |_  \__ \ | (_| |  __/
//  |_|  \_\_|\__, |_| |_|\__| |___/_|\__,_|\___|
//             __/ |                             
//            |___/                              
////////////////////////////////////////////////////

    if ((r1.pressing or (r2.pressing and not r2.exhausted)) and liftCurrentState != Out) liftAction(Out);

    if (liftCurrentState == Out) {
      if (r2.pressing and not r2.exhausted) lift.asyncControl = false, liftMotors.spin(reverse, 12, volt);
      else if (r1.pressing) lift.asyncControl = false, liftMotors.spin(forward, 12, volt);
      else lift.asyncControl = true, lift.move(lift.currentHeight, 0);
    } else {
      lift.asyncControl = true;
    }

/////////////////////////////////////////////////////////////////////
//   __  __ _            _    _           _       _   _             
//  |  \/  (_)          | |  | |         | |     | | (_)            
//  | \  / |_ ___  ___  | |  | |_ __   __| | __ _| |_ _ _ __   __ _ 
//  | |\/| | / __|/ __| | |  | | '_ \ / _` |/ _` | __| | '_ \ / _` |
//  | |  | | \__ \ (__  | |__| | |_) | (_| | (_| | |_| | | | | (_| |
//  |_|  |_|_|___/\___|  \____/| .__/ \__,_|\__,_|\__|_|_| |_|\__, |
//                             | |                             __/ |
//                             |_|                            |___/ 
/////////////////////////////////////////////////////////////////////

    if (b.newPress) {showingTemps = !showingTemps; Controller.rumble(".");}
    if (x.newPress) {logoIndex += 1; Controller.rumble(".");}
    if (logoIndex > 3) {logoIndex = 1;}

    if (upArrow.newPress) {
      display = false;
      chassis.calibrateIMUs();
      Controller.rumble(".");
      display = true;
    }

    if (downArrow.newPress) {
      liftAction(Recalibrate, true);
    }

    // if (Controller.Axis2.position() > 90 and liftCurrentState == DownHigh or liftCurrentState == DownLow) {
    //   liftAction(ZiptieMech);
    // }

    delay(1);
  }
}

int main() {
  Competition.autonomous(autonomous);
  Competition.drivercontrol(driver);

  initialize();

  while (true) {
    wait(100, msec);
  }
}
