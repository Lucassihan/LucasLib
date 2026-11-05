#include "cmath"
#include "misc/driverControllers.h"
#include "misc/util.h"
#include "coreConfigs.h"

// The forward cut is Kobelib's: its 0.127 and /127 cancel the same way 0.12 and /120 do.
static void arcadeDrive(const controller::axis& turnAxis, double turnImportance, double maxSlew, double kTurn, double kForward) {
    leftDrive.setStopping(coast);
    rightDrive.setStopping(coast);

    double turnVal    = expo(turnAxis.position(percent) / 100.0, kTurn) * 100.0;
    double forwardVal = expo(Controller.Axis3.position(percent) / 100.0, kForward) * 100.0;

    // Slew rate limiter — prevents tippy direction reversals on Axis3. Accel and decel stay equal:
    // slew() counts the second half of a reversal as accelerating, so a decel-only limit lets it through.
    static double slewedForward = 0.0;
    slewedForward = slew(forwardVal, slewedForward, maxSlew, maxSlew);

    // Convert to volts
    double turnVolts    = turnVal * 0.12;
    double forwardVolts = slewedForward * 0.12 * (1 - (std::abs(turnVolts) / 120.0) * turnImportance);

    voltageDrive(forwardVolts + turnVolts, forwardVolts - turnVolts);
}

void arcadeDriveFcn(double turnImportance, double maxSlew, double kTurn, double kForward) {
    arcadeDrive(Controller.Axis1, turnImportance, maxSlew, kTurn, kForward);
}

void singleStickDriveFcn(double turnImportance, double maxSlew, double kTurn, double kForward) {
    arcadeDrive(Controller.Axis4, turnImportance, maxSlew, kTurn, kForward);
}
