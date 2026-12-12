// SPDX-License-Identifier: GPL-3.0-only
// V7 GPU lab: starts, runs every step that is left, saves the results and closes itself.

#include <orbis/SystemService.h>

#include "lab.h"
#include "platform.h"

int main() {
    platform::breadcrumb("V7 GPU lab, build " LAB_BUILD ": started, nothing else has happened yet\n");
    platform::notify("V7 GPU lab is running. It takes about two minutes and closes by itself.\n"
                     "If it closes early, start it again: it goes on.");
    const lab::End end = lab::run(LAB_BUILD);
    platform::notify(end == lab::End::Finished
                     ? "V7 GPU lab: finished. The results are on the USB drive (V7-GPULAB-results.txt)."
                     : "V7 GPU lab: the GPU did not answer. Restart the console, then start the lab again.");
    platform::sleep(6000000);   // time to read it
    sceSystemServiceLoadExec("exit", nullptr);
    for (;;) {
        platform::sleep(1000000);
    }
}
