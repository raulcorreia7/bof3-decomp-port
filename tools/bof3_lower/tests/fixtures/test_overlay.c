/* Unit test: overlay prefixing, non-const RAM global stripping into psx_globals.h,
 * const retention, and indirect function-pointer call routing. */
typedef unsigned long u32;
typedef void (*Callback)(void);

/* Resident extern (must NOT be prefixed). */
extern int Resident_Helper(int x);

/* Non-const RAM globals/statics (must be stripped to psx_globals.h and overlay-prefixed). */
u32 g_OvCounter = 0;
static u32 s_OvTable[4];

/* Const data (must NOT be stripped to psx_globals.h). */
static const u32 s_OvConstWeights[2] = {3u, 5u};

static void Ov_StepA(void) {
    g_OvCounter += s_OvConstWeights[0];
}

static void Ov_StepB(void) {
    g_OvCounter += s_OvConstWeights[1];
}

void Ov_RunEntry(Callback external_cb) {
    s_OvTable[0] = (u32)sizeof(s_OvTable);
    Ov_StepA();
    Ov_StepB();
    if (external_cb != 0) {
        external_cb();
    }
    g_OvCounter += (u32)Resident_Helper(2);
}
