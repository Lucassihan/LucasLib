#include "autoReset/autoReset.h"  // AutoReset, wallPlane, DistanceSensorOffset, chassis, TO_RAD, DistSensor1..4
#include <cmath>

// Corrected X of the tracking center, from a sensor squared to an X wall (walls at ±wallPlane on X).
//   edgeSign = +1 for the +X wall, -1 for the -X wall.
//   mount = the sensor's local {x (right), y (forward)} offset from the tracking center.
// Same trig as the old readWall's faceAxis: with the robot square, the face sits at
// edgeSign*(wallPlane - reading) on the wall's axis; subtract the mount's field-frame component.
double AutoReset::wallX(double reading, double edgeSign, DistanceSensorOffset mount) {
  double mountFieldX = mount.y * sin(TO_RAD(chassis.h)) + mount.x * cos(TO_RAD(chassis.h));
  return edgeSign * (wallPlane - reading) - mountFieldX;
}

double AutoReset::wallY(double reading, double edgeSign, DistanceSensorOffset mount) {
  double mountFieldY = mount.y * cos(TO_RAD(chassis.h)) - mount.x * sin(TO_RAD(chassis.h));
  return edgeSign * (wallPlane - reading) - mountFieldY;
}

// Move `modify` by the weighted step from `from` toward `to` (trust: 0 = stay put, 1 = snap). Blends
// in the pose frame (from -> to) and applies the step onto the tracked coord, so it stays correct even
// when trackedX/Y carry a tracker offset over chassis.x/y.
double AutoReset::blend(double modify, double from, double to, double trust) {
  return modify + trust * (to - from);
}

// --- continuous-correction helpers ---

// Sensor facings in the robot frame (x = right, y = forward), per the mount layout (unit-circle,
// heading 0 = nose at field +Y):  s1 = +90 forward(+Y), s2 = 0 right(+X), s3 = 180 left(-X),
// s4 = 270 back(-Y).
static void facing(int sensor, double& fx, double& fy) {
  switch (sensor) {
    case 1: fx = 0; fy = 1; break;
    case 2: fx = 1; fy = 0; break;
    case 3: fx = -1; fy = 0; break;
    default: fx = 0; fy = -1; break;  // s4
  }
}

// Degrees the heading sits off the nearest multiple of 90 (0 = perfectly square to the walls).
double AutoReset::offSquare(double h) {
  double off = fmod(h, 90);
  if (off < 0) off += 90;
  return fmin(off, 90 - off);
}

// The sensor whose beam, at the current heading, points most nearly along field direction (dx, dy).
// One sensor is always within 45° of any cardinal, so this always returns 1..4; the caller's square
// gate decides whether it is actually aimed at the wall.
int AutoReset::sensorAimedAt(double dx, double dy) {
  double hr = TO_RAD(chassis.h);
  int best = 1;
  double bestDot = -2;
  for (int s = 1; s <= 4; s++) {
    double fx, fy;
    facing(s, fx, fy);
    double beamX = fy * sin(hr) + fx * cos(hr);  // facing rotated into the field frame
    double beamY = fy * cos(hr) - fx * sin(hr);
    double dot = beamX * dx + beamY * dy;
    if (dot > bestDot) { bestDot = dot; best = s; }
  }
  return best;
}

double AutoReset::sensorReading(int sensor) {
  switch (sensor) {
    case 1: return DistSensor1.objectDistance(inches);
    case 2: return DistSensor2.objectDistance(inches);
    case 3: return DistSensor3.objectDistance(inches);
    default: return DistSensor4.objectDistance(inches);
  }
}

DistanceSensorOffset AutoReset::mountOf(int sensor) {
  switch (sensor) {
    case 1: return sensor1Offset;
    case 2: return sensor2Offset;
    case 3: return sensor3Offset;
    default: return sensor4Offset;
  }
}
