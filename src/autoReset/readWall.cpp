#include "autoReset/autoReset.h"  // AutoReset, chassis, DistSensor1..4
#include "debugger/debugger.h"  // debugger::readWall / readWallBefore

// One-shot wall reset. Read one distance sensor squared to `wall` and hard-snap the pose on that
// wall's axis via chassis.setPos. Walls 1 & 3 set X (+X / -X), walls 2 & 4 set Y (+Y / -Y).
//    2
// 3     1
//    4
void AutoReset::readWall(int wall, int sensor) {
  double               reading = 0;
  DistanceSensorOffset mount;

  if (sensor == 1) {
    reading = DistSensor1.objectDistance(inches);
    mount   = sensor1Offset;
  } else if (sensor == 2) {
    reading = DistSensor2.objectDistance(inches);
    mount   = sensor2Offset;
  } else if (sensor == 3) {
    reading = DistSensor3.objectDistance(inches);
    mount   = sensor3Offset;
  } else if (sensor == 4) {
    reading = DistSensor4.objectDistance(inches);
    mount   = sensor4Offset;
  }

  // walls 1 & 2 are positive edges, walls 3 & 4 negative
  double edgeSign = (wall <= 2) ? 1 : -1;

  debugger::readWallBefore();  // snapshot the pre-correction pose (no-op unless capturing)

  if (wall == 1 or wall == 3) {
    chassis.setPos(wallX(reading, edgeSign, mount), chassis.y, chassis.h);
  } else if (wall == 2 or wall == 4) {
    chassis.setPos(chassis.x, wallY(reading, edgeSign, mount), chassis.h);
  }

  debugger::readWall(wall, sensor);  // log the correction (pre snapshot -> corrected pose)
}
