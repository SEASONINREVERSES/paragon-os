/* ============================================================================
 * Paragon OS Milestone 68.3 — Legacy Ring 0 OOBE Retired
 *
 * Ring 3 \APEX\OOBE.EXE (apps/oobe/paragon_oobe.c) supervised by WINLOGON.EXE
 * is the sole authoritative first-boot OOBE path. Retained minimal profile
 * accessors below for backwards symbol compatibility only.
 * ============================================================================ */
#include "apex_types.h"
#include "apex_hal.h"
#include "apex_oobe.h"

static APEX_USER_PROFILE g_UserProfile = {
    .SetupCompleted = TRUE,
    .ComputerName   = "PARAGON-PC",
    .Username       = "Admin",
    .Password       = ""
};

const APEX_USER_PROFILE *OobeGetUserProfile(void) {
    return &g_UserProfile;
}

BOOLEAN OobeIsCompleted(void) {
    return g_UserProfile.SetupCompleted;
}

BOOLEAN OobeRunGraphicalSetup(void) {
    HalDisplayString("[OOBE] Legacy Ring 0 oobe_gui retired; use Ring 3 \\APEX\\OOBE.EXE.\n");
    g_UserProfile.SetupCompleted = TRUE;
    return TRUE;
}
