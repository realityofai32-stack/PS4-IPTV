V7 GPU LAB (VGPU00001)
======================

What it is
  A small test program of its own. It finds out whether V7's motion smoothing could run on the PS4's GPU: whether GPU
  programs run at all, whether their results are exactly right, how fast they are, and whether they work beside the
  library that draws V7 (Piglet).
  It is NOT part of V7 Player. It does not read or change V7's settings, profiles or downloads. Its own data are in
  /data/V7GPULAB. It is for the base PS4 only (on a PS4 Pro it does nothing).

What to do
  1. Install the package. Connect the USB drive.
  2. Start "V7 GPU Lab". The screen stays black at first; later coloured squares appear. A message shows when it
     starts and when it has finished. It takes about two minutes and closes by itself.
  3. If it closes early or the console shows an error: start it again. The step that closed it is marked and never
     run again; the rest goes on.
  4. If a message asks for a restart of the console: restart it (hold the PS button > Power > Restart PS4), then start
     the lab again.
  5. If nothing happens for more than 3 minutes: close it with the PS button (Options > Close Application) and start it
     again. If the console does not react at all, hold its power button until it switches off, then start again.
  6. The results are in V7-GPULAB-results.txt on the USB drive. (Without a drive: /data/V7GPULAB/gpulab.log.)

Is it dangerous?
  It sends work to the GPU with the same system functions that games use. It changes nothing in the system software.
  A mistake can at worst close the program or freeze the console until it is restarted. Before anything is sent, the
  lab checks its own commands word by word; after work that never ended it sends nothing more.

The steps
  driver               the graphics driver's module is loaded and its functions are looked up (none is linked: on
                       this console they only exist after that, and a program that links them may not even start)
  memory, label        memory for both, then the first (empty) work: only a clock and a label are written
  fill                 a program with a known result, 40 times; nothing around the result may change
  copy, caches         memory speed; whether either side ever sees old data
  halve, search,       the parts of motion smoothing at 1080p, each compared with the processor's result byte by byte
  between
  job, sustained       all of it for one created picture; then 50 a second for 10 seconds
  no-state             without the driver's default state, as needed beside Piglet
  queue                the same through a compute queue of its own (the least documented way)
  piglet,              while Piglet draws pictures with V7's own shader: from the same thread, from a second one, and
  piglet-thread,       through the own queue. The drawn pixels are read back and compared.
  piglet-queue

What a good result means, and what not
  "passed" means: the results were exactly right on this console. The times are the GPU's own, measured with its clock.
  It does not mean that V7 already uses the GPU: it does not. These numbers decide whether that is worth building. The
  lab's motion search is simpler than V7's, so its times show what the GPU can do, not how good the pictures are.
