#pragma once

#include "ramsete/util/bezierUtils.h"
#include "ramsete/util/trajectoryUtils.h"

#include <vector>

// profile — turns a path into a schedule under three velocity ceilings: outer-wheel saturation v_max/(1 + |k|T/2), the authored per-segment maxVel, and a torque-aware acceleration sweep run forward then backward.
// Plan-time work on plain arrays; a few milliseconds, so it can run on the brain at the top of an auton.

struct PathSettings {
    // This route's ceiling, not the chassis's. -1 = fall back to ramsete.maxVel.
    double maxVel          = -1;    // in/s
    double maxAccel        = -1;    // in/s²   (-1 = ramsete.maxAccel)
    double maxDecel        = -1;    // in/s²   (-1 = maxAccel)

    double startVel      = 0;     // in/s in the first row (bake a hot entry)
    double endVel        = 0;     // in/s in the last row  (bake a hot exit)

    // Milliseconds of schedule between rows. Rows land on a clock, not on a distance, so they no
    // longer crowd up wherever the profile is slow — a row costs the same everywhere. The follower
    // interpolates either way, so this trades trace size against how finely a joint or a brake ramp
    // resolves. -1 = fall back to ramsete.sampleRate, the same way the three above do.
    double dt              = -1;    // ms

    // Where the follower stops tracking the schedule and parks like moveTo's close stage: once the
    // REFERENCE has this much schedule left, the movement latches the heading it has, and drivePID
    // drives the tracked inches to the last row while headingPID holds that heading. The law follows
    // a MOVING reference, so it has nothing to hold position with once the rows run out; the exit
    // conditions take it from here. Measured on the reference, not the robot, so a route that flies
    // past its own finish early cannot hand over on the flyby. 0 = never hand over, which leaves the
    // schedule as the only finish line.
    // Ignored on a hot exit: a nonzero endVel means the robot is meant to still be moving.
    double holdDistance    = 3;     // in
};

// Bakes a spline into a schedule. Direction flips between segments, and any segment marked stopEnd, become forced v = 0 cusps.
Trajectory createTrajectory(const std::vector<BezierSegment>& path,
                            bool backward = false,
                            PathSettings pathSettings = {});

// A forward route with settings. C++ fills defaults from the right only, so without this
// overload skipping the direction is impossible and every forward route has to spell `false`.
Trajectory createTrajectory(const std::vector<BezierSegment>& path, PathSettings pathSettings);
