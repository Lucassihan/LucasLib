#include "coreConfigs.h"

brain Brain;
controller Controller = controller(primary);

// Chassis
motor fl = motor(PORT11, ratio6_1, true);
motor ml = motor(PORT12, ratio18_1, true);
motor bl = motor(PORT13, ratio6_1, true);

motor fr = motor(PORT20, ratio6_1, false);
motor mr = motor(PORT19, ratio18_1, false);
motor br = motor(PORT18, ratio6_1, false);

motor_group leftDrive = motor_group(fl, ml, bl);
motor_group rightDrive = motor_group(fr, mr, br);

// Odometry and Heading
inertial IMU1 = inertial(PORT16);
inertial IMU2 = inertial(PORT22);

rotation TX = rotation(PORT6, false);
rotation TY = rotation(PORT15, false);

//Odometry settings
OdometryConfig odometryConfig = {
//Main sensors for position tracking -- If they are unused, set them to nullptr or just delete the line. 
//For example, if you don't have a second IMU, set imu2 = nullptr, and the code will only use imu1 for heading tracking.
  .imu1               = &IMU1,
  .imu2               = nullptr,
  .yTracker           = &TY,
  .xTracker           = nullptr,

  //IMUs usually need a multiplier coefficient; they are never 100% accurate. All IMUs have different multipliers.
  .imu1_multiplier     = 720.0/721.9,
  .imu2_multiplier     = 1,

  //Tracker wheel effective diameters
  .yTrackerDiameter   = 2.0007502813555,
  .xTrackerDiameter   = 0,

  //Tracking wheel distance from robot tracking center on the corresponding axis.
  .yTrackerOffset     = 0,
  .xTrackerOffset     = -0.5,

  //These are used for both motor encoder tracking (if there is no Y tracker), or for expected heading calculation if there are 2 IMUs
  .trackwidth         = 23.0/2.0,
  .driveWheelDiameter = 2.75,
  .driveGearRatio     = 48.0/36.0,
  .driveEncoder       = middle, //Motor choosed for no tracker wheel odometry. Either front motors, middle motors, or back motors.
};

Odometry chassis(odometryConfig);