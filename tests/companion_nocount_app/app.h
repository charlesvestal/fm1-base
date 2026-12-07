/* SPDX-License-Identifier: MPL-2.0 */
/* The companion test app with the parameters' longer table and APP_PARAM_EPOCH, but neither APP_PARAM_COUNT nor
 * APP_PARAM_FIND (../companion_hooks_app with CPTEST_NO_COUNT), for tests/companion_test.py: a watch that finds the
 * table's end with app_param as it goes */
#pragma once
#define CPTEST_HOOKS 1
#define CPTEST_NO_COUNT 1
#include "../companion_app/app.h"
