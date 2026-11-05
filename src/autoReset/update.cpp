#include "autoReset/autoReset.h"  // AutoReset, chassis
#include <cmath>  // fabs

void AutoReset::update() {
  updateX();
  updateY();
}

void AutoReset::updateX() {
  xPassed = false;

  double edge = (chassis.x >= 0) ? 1 : -1;  //nearer X wall, from the pose
  int sensor = sensorAimedAt(edge, 0);  //sensor pointing at it, from the heading
  x = wallX(sensorReading(sensor), edge, mountOf(sensor));

  if (fabs(chassis.v) > maxLinearVel or fabs(TO_DEG(chassis.ω)) > maxAngularVel) return;  //moving too fast
  if (offSquare(chassis.h) > angleTol) return;  //not square enough
  if (fabs(chassis.x - x) > maxDifference) return;  //correction too big

  chassis.trackedX = blend(chassis.trackedX, chassis.x, x, trust);  // applyPoseOffsets rebuilds chassis.x
  xPassed = true;
}

void AutoReset::updateY() {
  yPassed = false;

  double edge = (chassis.y >= 0) ? 1 : -1;
  int sensor = sensorAimedAt(0, edge);
  y = wallY(sensorReading(sensor), edge, mountOf(sensor));

  if (fabs(chassis.v) > maxLinearVel or fabs(TO_DEG(chassis.ω)) > maxAngularVel) return;  //moving too fast
  if (offSquare(chassis.h) > angleTol) return;  //not square enough
  if (fabs(chassis.y - y) > maxDifference) return;  //correction too big

  chassis.trackedY = blend(chassis.trackedY, chassis.y, y, trust);
  yPassed = true;
}