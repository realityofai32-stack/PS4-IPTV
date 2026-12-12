/* SPDX-License-Identifier: GPL-3.0-only
 * CORE runner.inc explicitly loads GnmDriver AFTER Piglet, BEFORE Vdec modules.
 * Piglet presence and successful memory queries do not establish this dependency.
 */
#include "native_modules.h"
int hwi_native_dependencies(const HwiDependencyOps*o){
 if(!o || !o->gnm_load || !o->gnm_inventory || !o->core || !o->wrap || !o->videodec || !o->videodec_inventory)return -1;
 int handle=o->gnm_load();if(handle<0)return handle;
 int found=o->gnm_inventory();if(found<0)return found;if(found!=handle)return -1;
 int rc=o->core();if(rc)return rc<0?rc:-1;
 rc=o->wrap();if(rc)return rc<0?rc:-1;
 rc=o->videodec();if(rc)return rc<0?rc:-1;
 return o->videodec_inventory();
}
