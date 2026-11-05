#include "autoReset/autoReset.h"

//Wall reading distance sensors
distance DistSensor1 = distance(PORT7);
distance DistSensor2 = distance(PORT5);
distance DistSensor3 = distance(PORT22);
distance DistSensor4 = distance(PORT6);

AutoReset autoReset = {
  .on = false,
  .trust = 0.5,

  .maxLinearVel = 10,
  .maxAngularVel = 60,
  
  .angleTol = 20,
  .maxDifference = 4,
 
  .sensor1Offset = {.x = 2.982, .y = 2.341+1},
  .sensor2Offset = {.x = 6.039+0.6, .y = 0.858},
  .sensor3Offset = {.x = 0, .y = 0},
  .sensor4Offset = {.x = -6.039-0.6, .y = 0.858},
};