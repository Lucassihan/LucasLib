#include "ramsete/config.h"
#include "movement/odometry.h"
#include "misc/util.h"

Ramsete ramsete;

VelocityController vController;
VelocityController ωController;

void setRamseteSettings() {
    //chassis
    ramsete.trackwidth = odometryConfig.trackwidth;   // in, wheel to wheel

    //trajectory settings
    ramsete.maxVel     = 68.8;    // in/s, free speed on a straight
    ramsete.maxAccel   = 526;    // in/s²
    ramsete.sampleRate = 10.0;    // ms between baked rows; match the control loop

    //profile ceilings
    ramsete.velMargin   = 0.8;
    ramsete.torqueSlope = 0.8;
    ramsete.torqueFloor = 0.15;

    //ramsete law
    ramsete.b          = 0.02;    // stiffness, 1/in² (2654E's 45 /m², carried into inches)
    ramsete.zeta       = 0.4;     // damping
    ramsete.vMinGain   = 4.0;     // in/s floor inside k

    //adaptive clock strength
    ramsete.clockCoupling = 50;

    //ms of schedule left before the settle / line-cross exits are armed
    ramsete.exitWindow = 1500;

    //for moveTo
    ramsete.kLat         = 0.15;   // 1/in
}

void initializeVelocityControllerConstants() {
    vController.setSource(&chassis.v);
    vController.setConstants(0.1538, 0.0379, 0.1268, 0.3005, 1.378);
    vController.setIntegralSettings(1);

    ωController.setSource(&chassis.ω, TO_DEG(1));
    ωController.setConstants(0.0168, 0.00386, 0.5396, 0.0344, 0.1744);
    ωController.setIntegralSettings(1);
}