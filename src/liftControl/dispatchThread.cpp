#include "liftControl/dispatchThread.h"
#include "liftControl/controlThread.h"
#include "misc/controllerButtonMonitoring.h"
#include "main.h"

double lLow = 4.5; //6
double lHigh = lLow + 2;
double lPickup = lLow; //4.5
double lPinLow = 3; //3
double lPinHigh = 6;
double lCup = 2.5;
double lZiptieHigh = 22;
double lZiptieLow = 14;

double openForce = 12;
double holdForce = 3;

double leaveTarget = -1;

bool finished;

enum LiftState liftTargetState;
enum LiftState liftCurrentState;

void waitUntilFinished() {
    while (not finished) delay(10);
}

void liftAction(enum LiftState state, bool wait) {
    finished = false;
    liftTargetState = state;
    liftCurrentState = state;
    if (wait) waitUntilFinished();
}

void downHigh() {

    clawMotor.spin(forward, lift.currentHeight < lHigh ? 12 : 0, volt);

    lift.move(lHigh);
    lift.waitUntil(0.5);
    clawMotor.stop(coast);

    finished = true;
    liftTargetState = Idle;
}

void downLow() {
    clawMotor.spin(forward,12,volt);

    lift.move(lLow);
    lift.waitUntil(3);

    finished = true;
    liftTargetState = Idle;
}

void pickup() {
    clawMotor.spin(reverse, openForce, volt);

    lift.move(lPickup);
    lift.waitUntil(3);

    finished = true;
    liftTargetState = Idle;
}

void pickupClose() {
    clawMotor.spin(forward, 12, volt);

    delay(100);
    if (leaveTarget == -1) lift.move(lHigh);
    else lift.move(leaveTarget);

    leaveTarget = -1;
    finished = true;
    liftTargetState = Idle;

}

void out() {
    clawMotor.spin(forward, 4, volt);

    finished = true;
    liftTargetState = Idle;
}

void pinModeLow() {
    clawMotor.spin(forward, 12, volt);

    lift.move(lPinLow);

    finished = true;
    liftTargetState = Idle;
}

void pinModeHigh() {
    clawMotor.spin(forward, 12, volt);

    lift.move(lPinHigh);

    finished = true;
    liftTargetState = Idle;
}

void ziptieMech() {
    clawMotor.stop(coast);

    lift.move(lZiptieHigh);
    lift.waitUntil(3);
    lift.move(lZiptieLow);

    finished = true;
    liftTargetState = Idle;
}

void recalibrate() {
    lift.asyncControl = false;
    lift.settled = false;
    lift.lastMovingTime = 0;

    liftMotors.spin(reverse, 12, volt);
    delay(100);

    while (not lift.settled) delay(10);
    lift.setPosition(0);
    lift.asyncControl = true;

    liftTargetState = Idle;
    finished = true;

    liftAction(DownHigh);
}

int liftControlTask() {
    while (true) {
        lift.update();

        delay(10);
    }
}

int liftDispatchTask() {
    while (true) {
        switch (liftTargetState) {
            case Idle: //Do nothing
                break;
            case DownHigh:
                downHigh();
                break;
            case DownLow:
                downLow();
                break;
            case Pickup:
                pickup();
                break;
            case Out:
                out();
                break;
            case PinModeLow:
                pinModeLow();
                break;
            case PinModeHigh:
                pinModeHigh();
                break;
            case Recalibrate:
                recalibrate();
                break;
            case PickupClose:
                pickupClose();
                break;
            case ZiptieMech:
                ziptieMech();
                break;
        }
        delay(10);
    }
}
