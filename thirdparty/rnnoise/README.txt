RNNoise (Xiph.Org / Jean-Marc Valin), BSD-3-Clause (see COPYING): the recurrent-network noise suppressor.
Taken from the copy in https://github.com/werman/noise-suppression-for-voice (external/rnnoise, commit 9c4e5c2, model 0b50c45),
sources and headers side by side. Only RNNoise's own BSD code is here; the GPL plugin wrapper of that project is not used:
LiveRig's insert (plugins/denoise) is its own code.
One change: x86/x86cpu.h includes "../common.h" (was "common.h"), as the Android project has no include path for this folder.
