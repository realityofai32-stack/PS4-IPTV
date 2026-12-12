/* SPDX-License-Identifier: GPL-3.0-or-later
 * NG13-FIX2: the steps the hardware decoder's crash marker can name that the app treats differently. C and C++. */
#ifndef PS4IPTV_PLAYER_HWDEC_CRASH_STEPS_H
#define PS4IPTV_PLAYER_HWDEC_CRASH_STEPS_H

/* Written before the decoder's diagnostic log is opened and replaced before the first native call: a run that ended
 * with this step never touched the decoder (NG13-FIX1's first start ended so, in the log export it then did). */
#define HWDEC_STEP_LOG_START "V7 HW3 diagnostic log start, before any native call"
/* From the first native call (firmware, modules) until the decoder is ready */
#define HWDEC_STEP_MODULES "V7 HW3 native module initialization; see append-only hwdec log"

#endif
