#include "liftControl/controlThread.h"
#include "liftControl/dispatchThread.h"
#include "util.h"

PID liftPID;
Lift lift;

void Lift::calculateHeight() {
    currentHeight = TO_RAD(liftMotors.position(degrees)) * winchRadius;
    lastHeight = currentHeight;

    if (target > liftMax) target = liftMax;
}

void Lift::updateSettled() {
    if (v != 0) {
        settled = false;
        lastMovingTime = Brain.timer(msec);
    } else if (Brain.timer(msec) - lastMovingTime >= 250) {
        settled = true;
    }
}

void Lift::update() {
    double prevHeight = currentHeight;
    calculateHeight();

    v = (currentHeight - prevHeight) / 0.01;   // in/s, control task ticks every 10ms

    updateSettled();

    error = target - currentHeight;
    output = liftPID.calculateOutput(error);
    // if (output < 0) {
    //     output = takeSmallerBetween(output, 12);
    // }

    feedForwardTerm = kFeedForward;

    if (asyncControl) liftMotors.spin(forward, output + feedForwardTerm, volt);

    if (currentHeight < 0) lift.setPosition(0);
}

void Lift::move(double targetHeight) {
    target = targetHeight;
    if (target < 0) target = 0;
    error  = target - currentHeight;
}

void Lift::move(double targetHeight, double minOutput) {
    liftPID.minOutput = minOutput;
    move(targetHeight);
}

void Lift::waitUntil(double errorLessThan) {
    while (fabs(error) > errorLessThan) {
        delay(10);
    }
}

void Lift::setPosition(double height) {
    liftMotors.setPosition(TO_DEG(height / winchRadius), degrees);
}