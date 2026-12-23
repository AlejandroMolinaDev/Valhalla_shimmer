Frozen copy of the DSP engine (source/dsp) as of commit 37a64ea, in namespace ab::refdsp: the reference for NullTests and ab_bench.
Refresh it (copy, then rename ab::dsp -> ab::refdsp and AB_DENORMALS_ -> AB_REF_DENORMALS_) only when the sound is changed on purpose.
