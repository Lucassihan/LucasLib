#pragma once
#include "vex.h"
#include "util.h"

using namespace vex;

enum DriveEncoderPosition {
  front = 0,
  middle = 1,
  back = 2
};

// Where a wall-reset distance sensor is mounted, as axis distances from the tracking center in the robot's LOCAL frame.
struct DistanceSensorOffset {
  double x = 0;   // + = sensor face sits to the right of the tracking center
  double y = 0;   // + = sensor face sits in front of the tracking center
};

struct OdometryConfig {
  inertial* imu1               = nullptr;
  inertial* imu2               = nullptr;  // omit for single-IMU
  rotation* yTracker           = nullptr;  // omit to use motor encoders for Y
  rotation* xTracker           = nullptr;  // omit for no X tracking

  double    imu1_multiplier    = 1.0;
  double    imu2_multiplier    = 1.0;
  
  double    yTrackerDiameter   = 0;
  double    xTrackerDiameter   = 0;

  double    yTrackerOffset     = 0;
  double    xTrackerOffset     = 0;

  double    trackwidth         = 0;
  double    driveWheelDiameter = 0;        // used for motor-encoder Y and heading tiebreaker
  double    driveGearRatio     = 1.0;      // wheel rotations per motor rotation
  DriveEncoderPosition driveEncoder = front;  // which motor pair to use for motor-encoder Y tracking
};

class Odometry {
public:
  double x = 0;   // desired tracking point (what movements read), derived by applyPoseOffsets
  double y = 0;
  double h = 0;

  // Raw integrated pose: the intersection of the two tracker axes, before mount offsets.
  double trackedX = 0;
  double trackedY = 0;

  // Wheel-rolled distance in the robot's local frame since the last clearTrackedInches().
  double yInchesTracked = 0;
  double xInchesTracked = 0;

  // Tracker mount offsets, copied from config so odometryTask can hand them to applyPoseOffsets. Both 0 = track the axis intersection.
  double xTrackerOffset = 0;   // X tracker's forward (+Y) distance from the desired tracking point
  double yTrackerOffset = 0;   // Y tracker's lateral (+X) distance

  Odometry(OdometryConfig config);

  void seedBaselines();   // take every delta baseline off the live devices; odometryTask calls it once before its loop

  void setPos(double newX, double newY, double newH);

  // --- per-tick tracking, driven by odometryTask (HongKou straight-line model) ---
  void   trackHeading();                    // fuse the IMU(s) and advance heading; runs every tick
  bool   yEncoderPublishedNewData();        // accumulation gate; CONSUMES the stamp
  bool   xEncoderPublishedNewData();        // false with no X tracker
  void   trackY();                          // scale to inches and integrate into the axis-intersection point
  void   trackX();
  void   applyPoseOffsets(double offsetX, double offsetY);  // intersection point → desired tracking point; call after trackY/trackX
  void   updateω();                         // fills `ω` off the IMU's gyro rate; runs every tick
  void   updateV();                         // fills `v` off the Y tracker or drive pair; runs every tick
  uint32_t yDeviceStamp();                  // publish clock of whichever device feeds Y (tracker, or the left drive motor)

  void clearTrackedInches();
  void calibrateIMUs();                     // calibrates every configured IMU and blocks until all report done

  double wrapAngle(double angle);
  double distanceTo(double targetX, double targetY, bool backward = false);

  // Signed radius (in) of the arc the robot is on, r = v/ω. Sign follows heading change (CW+); near-straight returns 1e9.
  double travelArcRadius();
  double forwardProgress(double startX, double startY, double headingDeg);
  // No `backward` on the heading errors: a heading is always where the NOSE points. The 180 a tail-first approach needs belongs to angleToPoint.
  double wrappedHeadingError(double targetH);
  double positiveHeadingError(double targetH);
  double negativeHeadingError(double targetH);
  double angleToPoint(double targetX, double targetY, bool backward = false);
  double wrappedPointHeadingError(double targetX, double targetY, bool backward = false);
  double positivePointHeadingError(double targetX, double targetY, bool backward = false);
  double negativePointHeadingError(double targetX, double targetY, bool backward = false);

  //v in inches/s, ω in rad/s. v is smoothed — this is what the velocity layer reads through setSource.
  //Both come straight off a device, v the vertical encoder and ω the gyro, so a setPos moves neither.
  double v;
  double ω;

  // v before smoothing. Nothing steers off it; it is what a trace should carry if the question is
  // how noisy the measurement itself is.
  double vRaw;

  bool hasYTracker;
  bool hasXTracker;

private:
  OdometryConfig odomConfigs;

  bool hasSecondIMU;

  motor* leftEncoder;
  motor* rightEncoder;

  bool imu1Dead  = false;
  bool imu2Dead  = false;

  double lastIMU1     = 0;
  double lastIMU2     = 0;
  double lastYPos     = 0;   // Y accumulation baseline (raw deg); advances only when Y accumulates
  double lastXPos     = 0;   // X accumulation baseline (raw deg); advances only when X accumulates
  uint32_t lastYStamp = 0;   // publish clock of the device feeding each axis, in the DEVICE's own ms
  uint32_t lastXStamp = 0;
  double lastLeftPos  = 0;
  double lastRightPos = 0;

  // Heading change (deg) banked since the last Y accumulation. Half re-centers the Y step on its window midpoint; the full swing feeds velocity and arc radius.
  double dhAccumDeg = 0;
  double dhAccumDegX = 0;   // same for the X window, zeroed by trackX, so each axis places its step at its own midpoint heading

  uint64_t lastTrackTime = 0;


  double resolveHeading(double dIMU1, double dIMU2, double dLDeg, double dRDeg);
  double motorDegsToInches(double deg);
  double trackerDegsToInches(double deg, double diameter);
  double yRawDeltaDeg();       // raw rotation since the last accumulation, BEFORE scaling
  double xRawDeltaDeg();
  double yEncoderFullScale();  // what the vertical encoder reads at free speed, in its own units/s
  double yRawPosition();       // current raw Y reading (tracker deg, or avg drive-encoder deg)
  double xRawPosition();       // current raw X reading (tracker deg, or 0 with no X tracker)
};

extern OdometryConfig odometryConfig;
extern Odometry chassis;

int odometryTask();
