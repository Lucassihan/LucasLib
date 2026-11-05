#pragma once
#include "movement/odometry.h"   // DistanceSensorOffset, extern Odometry chassis
#include "util.h"                // TO_RAD, TO_DEG

// Perpendicular distance from field center to a wall face, inches. The sensor ranges to the wall, so
// this must be the real interior half-width. TODO: 72 assumes a full 144" field; a real VEX field
// interior is ~140.5" (≈70.2 half). The old readWall used 48 (wrong). Measure and pin the real value.
inline constexpr double wallPlane = 72.0;

// Distance-sensor wall correction. Everything is public: the control knobs + mounts (config) and the
// last read's result (state) share the object. Only a handful of fields, so no separate config struct
// like OdometryConfig -- that pattern earns its keep on Odometry (~20 self-labeling parameters kept
// apart from the runtime pose); AutoReset has neither problem.
class AutoReset {
public:
  bool on;   // master enable for the continuous correction
  double trust;          // how far the pose moves toward each accepted read (1 = full snap)
  double maxLinearVel;   // in/s, reads only count below this drive speed
  double maxAngularVel;  // deg/s, and below this turn rate
  double angleTol;
  double maxDifference;


  // Sensor mounts -- each face's position from the tracking center, in the ROBOT frame:
  // x = inches to the right (+X), y = inches in front (+Y). Both signed.
  DistanceSensorOffset sensor1Offset;
  DistanceSensorOffset sensor2Offset;
  DistanceSensorOffset sensor3Offset;
  DistanceSensorOffset sensor4Offset;

  // Last corrected axis coordinate, and whether the last read cleared every gate.
  double x = 0;
  double y = 0;
  bool xPassed = false;
  bool yPassed = false;

  // Corrected tracking-center coordinate from a sensor squared to a wall.
  //   edgeSign = +1 for the positive wall, -1 for the negative; mount = that sensor's offset.
  double wallX(double reading, double edgeSign, DistanceSensorOffset mount);
  double wallY(double reading, double edgeSign, DistanceSensorOffset mount);

  // Hard wall reset: read one sensor squared to `wall` (1..4) and snap the pose via chassis.setPos.
  void readWall(int wall, int sensor);

  // Gated continuous correction: pose+heading pick the sensor aimed at the nearer wall on each axis,
  // gate the read, and blend it into the pose (through chassis.trackedX/Y). Call once per odom tick.
  void update();    // runs updateX() then updateY()
  void updateX();
  void updateY();

  // Helpers (defined in util.cpp).
  static double offSquare(double h);                 // degrees off the nearest multiple of 90
  static int    sensorAimedAt(double dx, double dy); // sensor whose beam best points along (dx, dy)
  static double sensorReading(int sensor);           // that sensor's objectDistance, inches
  DistanceSensorOffset mountOf(int sensor);          // that sensor's mount offset
  static double blend(double modify, double from, double to, double trust);  // step `from`->`to` by trust, onto `modify`
};

extern distance DistSensor1;
extern distance DistSensor2;
extern distance DistSensor3;
extern distance DistSensor4;

extern AutoReset autoReset;
