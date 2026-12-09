#include "movement/odometry.h"
#include "coreConfigs.h"
#include "util.h"
#include "misc/sylibUtilities.h"
#include "debugger/debugger.h"
#include "autoReset/autoReset.h"

#include <cmath>

static motor* pickMotor(DriveEncoderPosition pos, motor& f, motor& m, motor& b) {
  if (pos == middle) return &m;
  if (pos == back)   return &b;
  return &f;
}

//constructor
Odometry::Odometry(OdometryConfig config) : odomConfigs(config) {
  hasYTracker  = (odomConfigs.yTracker  != nullptr);
  hasXTracker  = (odomConfigs.xTracker  != nullptr);
  hasSecondIMU = (odomConfigs.imu2      != nullptr);

  leftEncoder  = pickMotor(odomConfigs.driveEncoder, fl, ml, bl);
  rightEncoder = pickMotor(odomConfigs.driveEncoder, fr, mr, br);

  // No device reads here: chassis is a global, so this runs during static init before the
  // devices have reported, and every position would seed as 0. odometryTask calls seedBaselines
  // once they are live.

  // Expose the configured mount offsets, then seed the intersection point consistent with the
  // start pose (x = y = h = 0): trackedX/trackedY = (x, y) + the offset vector rotated by heading.
  xTrackerOffset = odomConfigs.xTrackerOffset;
  yTrackerOffset = odomConfigs.yTrackerOffset;

  double hr = TO_RAD(h);
  trackedX = x + ( yTrackerOffset * cos(hr) + xTrackerOffset * sin(hr));
  trackedY = y + (-yTrackerOffset * sin(hr) + xTrackerOffset * cos(hr));
}

//Baselines every delta is measured from. The rotation sensor and IMU keep their counts between
//program runs while the brain stays on, so a baseline read before the devices report (static init
//returns 0) makes the first window integrate the whole stored count as motion.
void Odometry::seedBaselines() {
  lastIMU1     = odomConfigs.imu1->rotation(rotationUnits::deg);
  lastLeftPos  = leftEncoder->position(rotationUnits::deg);
  lastRightPos = rightEncoder->position(rotationUnits::deg);

  if (hasSecondIMU) {
    lastIMU2 = odomConfigs.imu2->rotation(rotationUnits::deg);
  }

  lastYPos = yRawPosition();
  lastXPos = xRawPosition();

  lastYStamp = yDeviceStamp();
  lastXStamp = hasXTracker ? odomConfigs.xTracker->timestamp() : 0;

  dhAccumDeg  = 0;
  dhAccumDegX = 0;
}

//setPos
void Odometry::setPos(double newX, double newY, double newH) {
  x = newX;
  y = newY;
  h = newH;

  // x/y is the desired point; back-compute the intersection point that trackX/trackY integrate,
  // so the next applyPoseOffsets reproduces this pose exactly. (trackedX/trackedY = desired + R(h)*offset.)
  double hr = TO_RAD(newH);
  trackedX = newX + ( yTrackerOffset * cos(hr) + xTrackerOffset * sin(hr));
  trackedY = newY + (-yTrackerOffset * sin(hr) + xTrackerOffset * cos(hr));

  // Neither velocity needs anything from here. v comes off the encoder and ω off the gyro, and a
  // setPos touches neither device, so a teleport cannot read as motion in either channel.
}

//conversion helpers
double Odometry::motorDegsToInches(double deg) {
  return deg * (odomConfigs.driveWheelDiameter * M_PI * odomConfigs.driveGearRatio) / 360.0;
}

double Odometry::trackerDegsToInches(double deg, double diameter) {
  return deg * (diameter * M_PI) / 360.0;
}

//Degrees per second the vertical encoder reads at the drive's free speed. Only the sylib gain
//schedule uses it, to know what counts as a big acceleration on this device.
double Odometry::yEncoderFullScale() {
  double cartridgeRPM = 200;
  gearSetting cartridge = leftEncoder->getMotorCartridge();
  if (cartridge == ratio36_1) cartridgeRPM = 100;
  else if (cartridge == ratio6_1) cartridgeRPM = 600;

  //Drive encoders read the motor's own output shaft, so the external gear ratio isn't in it yet.
  if (not hasYTracker or odomConfigs.yTrackerDiameter <= 0) return cartridgeRPM * 6;

  double freeSpeed = cartridgeRPM * odomConfigs.driveGearRatio / 60.0
                     * M_PI * odomConfigs.driveWheelDiameter;   // in/s

  return freeSpeed / (M_PI * odomConfigs.yTrackerDiameter) * 360.0;
}

//Fills v and vRaw: forward speed of the tracking center, measured straight off the vertical
//encoder, with the sylib estimator supplying the degrees-per-second and the config geometry
//turning those into inches. Nothing from the fused pose is in the path, so a setPos or a wall
//reset cannot show up here as motion, and a heading error cannot bleed into the speed.
//No smoothing switch on the way out either: the EMA inside the estimator schedules its own
//window from measured acceleration, so there is no fixed sample count left for anyone to pick.
//Runs every tick — the estimator gates itself on the device's clock, and it wants a call per
//sample, not a call per accumulation.
void Odometry::updateV() {
  double   position  = 0;
  uint32_t timestamp = 0;

  if (hasYTracker) {
    position  = odomConfigs.yTracker->position(rotationUnits::deg);
    timestamp = odomConfigs.yTracker->timestamp();
  } else {
    //The positions come through the motor objects, not vexMotorPositionRawGet, because the raw
    //call ignores the reversed flag the left motors are built with — averaging raw counts would
    //cancel a straight drive to zero. The raw call is still how the motor's own update clock is
    //read, so it is made for the timestamp and the position it returns is thrown away.
    uint32_t motorClock = 0;
    vexMotorPositionRawGet(leftEncoder->index(), &motorClock);

    //Common mode is forward travel; a turn cancels. One clock covers the pair, the two motors
    //being at most a frame apart.
    position  = (leftEncoder->position(rotationUnits::deg)
                 + rightEncoder->position(rotationUnits::deg)) / 2.0;
    timestamp = motorClock;
  }

  double filteredDegPerSec = encoderVelocity(position, timestamp, yEncoderFullScale());
  double rawDegPerSec      = rawEncoderVelocity();

  if (hasYTracker) {
    v    = trackerDegsToInches(filteredDegPerSec, odomConfigs.yTrackerDiameter);
    vRaw = trackerDegsToInches(rawDegPerSec,      odomConfigs.yTrackerDiameter);

    //One tracker reads the speed of wherever it sits, and the tracking center sits ω times the
    //lateral offset away — the same yTrackerOffset applyPoseOffsets uses on the position, so the
    //two agree on where they are measuring.
    v    += ω * yTrackerOffset;
    vRaw += ω * yTrackerOffset;
  } else {
    //The drive pair straddles the center: the left wheel runs v + ω·trackwidth/2 and the right
    //runs v - ω·trackwidth/2, so their average is the center's speed with the turn already
    //cancelled. No offset correction to make.
    v    = motorDegsToInches(filteredDegPerSec);
    vRaw = motorDegsToInches(rawDegPerSec);
  }
}

//Raw Y reading (degrees), BEFORE scaling: the Y tracker if present, otherwise the average
//of the two drive encoders (their common-mode motion is forward travel).
double Odometry::yRawPosition() {
  if (hasYTracker) return odomConfigs.yTracker->position(rotationUnits::deg);
  return (leftEncoder->position(rotationUnits::deg) + rightEncoder->position(rotationUnits::deg)) / 2.0;
}

//Raw X reading (degrees), BEFORE scaling: the X tracker if present, otherwise 0 (no lateral tracking).
double Odometry::xRawPosition() {
  return hasXTracker ? odomConfigs.xTracker->position(rotationUnits::deg) : 0;
}

//heading resolution
double Odometry::resolveHeading(double dIMU1, double dIMU2, double dLDeg, double dRDeg) {
  double scaled1 = dIMU1 * odomConfigs.imu1_multiplier;
  double scaled2 = dIMU2 * odomConfigs.imu2_multiplier;

  if (not hasSecondIMU or imu2Dead) {
    return scaled1;
  }

  if (imu1Dead) {
    return scaled2;
  }

  if (fabs(scaled1 - scaled2) >= 15.0) {  // > one 10ms IMU step at top turn rate (11.5 deg)
    double dhWheelsDeg = (motorDegsToInches(dLDeg) - motorDegsToInches(dRDeg))
                         / odomConfigs.trackwidth * (180.0 / M_PI);

    if (fabs(scaled1 - dhWheelsDeg) <= fabs(scaled2 - dhWheelsDeg)) {
      imu2Dead = true;
      return scaled1;
    } else {
      imu1Dead = true;
      return scaled2;
    }
  }

  return (scaled1 + scaled2) / 2.0;
}

//trackHeading -- fuse the IMU(s), advance heading, apply the off-center offset translation.
//Runs every tick (heading is read from the IMU, never noise-gated by the encoders).
void Odometry::trackHeading() {
  double curIMU1 = odomConfigs.imu1->rotation(rotationUnits::deg);
  double curIMU2 = hasSecondIMU ? odomConfigs.imu2->rotation(rotationUnits::deg) : 0;
  double curLeft  = leftEncoder->position(rotationUnits::deg);
  double curRight = rightEncoder->position(rotationUnits::deg);

  double dIMU1 = curIMU1 - lastIMU1;
  double dIMU2 = curIMU2 - lastIMU2;
  double dLDeg = curLeft  - lastLeftPos;
  double dRDeg = curRight - lastRightPos;

  double dhDeg = resolveHeading(dIMU1, dIMU2, dLDeg, dRDeg);

  h += dhDeg;
  dhAccumDeg  += dhDeg;  // bank heading change for the next Y accumulation's midpoint + arc radius
  dhAccumDegX += dhDeg;  // parallel bank so trackX can place its step at the X window midpoint

  lastIMU1     = curIMU1;
  lastLeftPos  = curLeft;
  lastRightPos = curRight;
  if (hasSecondIMU) lastIMU2 = curIMU2;
}

//applyPoseOffsets -- derive the desired tracking point (x, y) from the integrated intersection
//point (trackedX, trackedY). The intersection sits a fixed vector off the desired point in the robot
//frame, so the desired point is the intersection minus that vector rotated into the field:
//  x = trackedX - (offsetY*cos h + offsetX*sin h)
//  y = trackedY - (-offsetY*sin h + offsetX*cos h)
//With both offsets 0 this collapses to x = trackedX, y = trackedY. It's a pure function of
//(trackedX, trackedY, h), so it always lands exactly right for the current state -- no accumulated
//offset state to drift.
//  offsetX = X tracker's forward (+Y) offset; offsetY = Y tracker's lateral (+X) offset.
void Odometry::applyPoseOffsets(double offsetX, double offsetY) {
  double hr = TO_RAD(h);
  double gx =  offsetY * cos(hr) + offsetX * sin(hr);
  double gy = -offsetY * sin(hr) + offsetX * cos(hr);

  x = trackedX - gx;
  y = trackedY - gy;
}

//Raw rotation (degrees) since the last accumulation. No side effects.
double Odometry::yRawDeltaDeg() {
  return yRawPosition() - lastYPos;
}

double Odometry::xRawDeltaDeg() {
  return xRawPosition() - lastXPos;
}

//Device publish clock, in the device's ms. vexMotorPositionRawGet is the only route to it.
uint32_t Odometry::yDeviceStamp() {
  if (hasYTracker) return odomConfigs.yTracker->timestamp();

  uint32_t stamp = 0;
  vexMotorPositionRawGet(leftEncoder->index(), &stamp);
  return stamp;
}

//Accumulation gate: one window per publish at any speed. CONSUMES the stamp -- call once per tick.
bool Odometry::yEncoderPublishedNewData() {
  uint32_t stamp = yDeviceStamp();
  if (stamp == lastYStamp) return false;

  lastYStamp = stamp;
  return true;
}

//No X tracker means no device to ask, and xRawPosition() is a constant 0.
bool Odometry::xEncoderPublishedNewData() {
  if (not hasXTracker) return false;

  uint32_t stamp = odomConfigs.xTracker->timestamp();
  if (stamp == lastXStamp) return false;

  lastXStamp = stamp;
  return true;
}

void Odometry::trackY() {
  double rawDeltaDeg = yRawDeltaDeg();

  double dYInches = hasYTracker ? trackerDegsToInches(rawDeltaDeg, odomConfigs.yTrackerDiameter)
                                : motorDegsToInches(rawDeltaDeg);

  double headingRad = TO_RAD(h - dhAccumDeg / 2.0);  // window midpoint, not end
  double gdx = dYInches * sin(headingRad);
  double gdy = dYInches * cos(headingRad);

  trackedX += gdx;
  trackedY += gdy;

  //Used for relative movements like driveForward()/driveBackward()
  yInchesTracked += dYInches;

  dhAccumDeg = 0;

  lastYPos += rawDeltaDeg;
}

void Odometry::trackX() {
  double rawDeltaDeg = xRawDeltaDeg();

  double dXInches = trackerDegsToInches(rawDeltaDeg, odomConfigs.xTrackerDiameter);

  double headingRad = TO_RAD(h - dhAccumDegX / 2.0);  // window midpoint, not end
  double gdx =  dXInches * cos(headingRad);
  double gdy = -dXInches * sin(headingRad);

  trackedX += gdx;
  trackedY += gdy;

  xInchesTracked += dXInches;

  lastXPos += rawDeltaDeg;
  dhAccumDegX = 0;  // X window consumed; start banking the heading swing afresh for the next step
}

//ω in rad/s, read off the gyro rather than differenced off the pose, so a setPos cannot read as
//rotation. Multipliers and dead-IMU verdicts are resolveHeading's, so ω and h believe one sensor.
void Odometry::updateω() {
  double rate1 = odomConfigs.imu1->gyroRate(axisType::zaxis, velocityUnits::dps)
                 * odomConfigs.imu1_multiplier;

  if (not hasSecondIMU or imu2Dead) {
    ω = TO_RAD(rate1);
    return;
  }

  double rate2 = odomConfigs.imu2->gyroRate(axisType::zaxis, velocityUnits::dps)
                 * odomConfigs.imu2_multiplier;

  ω = TO_RAD(imu1Dead ? rate2 : (rate1 + rate2) / 2.0);
}

//helper math
//Absolute field bearing (deg, 0 = +Y, CW+) from the robot to (targetX, targetY),
//flipped 180 if backward. This is the raw turn TARGET; wrappedPointHeadingError is
//just this minus current heading, wrapped. Kept separate so callers can offset the
//target (e.g. turnPID.targetOffset) BEFORE wrapping — adding to an already-wrapped error
//would turn the long way around near the ±180 boundary.
double Odometry::angleToPoint(double targetX, double targetY, bool backward) {
  double targetH = atan2(targetX - x, targetY - y) * (180.0 / M_PI);
  if (backward) targetH += 180;
  return targetH;
}

double Odometry::wrappedPointHeadingError(double targetX, double targetY, bool backward) {
  return wrapAngle(angleToPoint(targetX, targetY, backward) - h);
}

double Odometry::positivePointHeadingError(double targetX, double targetY, bool backward) {
  double error = wrappedPointHeadingError(targetX, targetY, backward);
  if (error < 0) error += 360.0;
  return error;
}

double Odometry::negativePointHeadingError(double targetX, double targetY, bool backward) {
  double error = wrappedPointHeadingError(targetX, targetY, backward);
  if (error > 0) error -= 360.0;
  return error;
}

double Odometry::wrappedHeadingError(double targetH) {
  return wrapAngle(targetH - h);
}

double Odometry::positiveHeadingError(double targetH) {
  double error = wrappedHeadingError(targetH);
  if (error < 0) error += 360.0;
  return error;
}

double Odometry::negativeHeadingError(double targetH) {
  double error = wrappedHeadingError(targetH);
  if (error > 0) error -= 360.0;
  return error;
}

double Odometry::wrapAngle(double angle) {
  while (angle > 180.0) {
    angle -= 360.0;
  }
  while (angle < -180.0) {
    angle += 360.0;
  }
  return angle;
}

double Odometry::distanceTo(double targetX, double targetY, bool backward) {
  double dx = targetX - x;
  double dy = targetY - y;
  double dist = sqrt(dx * dx + dy * dy);
  if (backward) dist = -dist;
  return dist;
}

//r = v/ω off the velocity channels, not a per-window ds/dθ: the window is one publish now, and
//the encoder and IMU clocks beat, so some windows caught no heading at all.
double Odometry::travelArcRadius() {
  if (fabs(ω) < 1e-6) return 1e9;   // straight
  return v / ω;
}

//Signed forward displacement from a captured start point, projected onto the
//given heading axis (0 = north, clockwise-positive). The forward unit vector at
//heading h is (sin h, cos h), matching the position update in trackY().
//Positive = moved forward along the axis, negative = moved backward.
//This is the pose-based replacement for the wheel-encoder yInchesTracked
//odometer: it reads straight off (x, y), so movement error follows the pose
//rather than raw encoders, and a pose correction just changes the current
//reading instead of being permanently accumulated.
double Odometry::forwardProgress(double startX, double startY, double headingDeg) {
  double axisRad = headingDeg * (M_PI / 180.0);
  return (x - startX) * sin(axisRad) + (y - startY) * cos(axisRad);
}

//Resets the cumulative tracked-inches counters. Called by clearAllValues() at the start of each movement.
void Odometry::clearTrackedInches() {
  yInchesTracked = 0;
  xInchesTracked = 0;
}

//The config decides which IMUs exist, so the caller never has to. Calibration zeroes the IMU's
//rotation, and trackHeading differences rotation tick to tick, so h absorbs that zeroing as one jump.
void Odometry::calibrateIMUs() {
  odomConfigs.imu1->calibrate();
  if (hasSecondIMU) odomConfigs.imu2->calibrate();

  while (odomConfigs.imu1->isCalibrating() or (hasSecondIMU and odomConfigs.imu2->isCalibrating())) {
    delay(10);
  }
}

double msSinceLastAutoReset = 0;
bool autoResetJustUpdated = false;
bool recievedNewEncoderData = false;

int odometryTask() {
  // Wait for the Y device's first publish so the baselines come from a live packet, not the
  // zeros static init saw. Bounded so an unplugged sensor cannot hold the task here.
  for (int i = 0; i < 200 and chassis.yDeviceStamp() == 0; i++) delay(1);
  chassis.seedBaselines();

  while (true) {
    chassis.trackHeading();

    //Both of these functions don't rely on robot pose
    chassis.updateω();
    chassis.updateV();

    if (chassis.yEncoderPublishedNewData()) {
      chassis.trackY();
      recievedNewEncoderData = true;
    }

    if (chassis.xEncoderPublishedNewData()) {
      chassis.trackX();
      recievedNewEncoderData = true;
    }

    if (autoReset.on and msSinceLastAutoReset >= 20) {
      autoReset.update();

      msSinceLastAutoReset = 0;
      autoResetJustUpdated = true;
    }
    
    if (recievedNewEncoderData or autoResetJustUpdated) {
      chassis.applyPoseOffsets(chassis.xTrackerOffset, chassis.yTrackerOffset);

      autoResetJustUpdated = false;
      recievedNewEncoderData = false;
    }

    msSinceLastAutoReset += 1;
    delay(1);
  }
}