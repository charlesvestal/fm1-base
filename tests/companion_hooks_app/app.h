/* SPDX-License-Identifier: MPL-2.0 */
/* The companion test app (../companion_app) with the parameters' optional hooks (CPTEST_HOOKS: APP_PARAM_EPOCH,
 * APP_PARAM_COUNT, APP_PARAM_FIND) and a longer table, X06 .. X39 after its six, for tests/companion_test.py; SysEx
 * cmd 5 v sets WAVE as the panel would (another engine: a new epoch), cmd 6 i v parameter i */
#pragma once
#define CPTEST_HOOKS 1
#include "../companion_app/app.h"
