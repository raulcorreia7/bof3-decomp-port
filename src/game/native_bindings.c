#include "menu/save_data.h"
#include "slus/exports.h"
#include "sys/cd.h"

u32* Bof3NativeEmiStepPtr(void)
{
    return &g_EmiStep;
}

void* Bof3NativeSeqStateA(void)
{
    return D_80148A50;
}

void* Bof3NativeSeqStateB(void)
{
    return D_8018E268;
}

unsigned long Bof3NativeSeqStride(void)
{
    return (unsigned long)SS_SEQ_TABSIZ;
}

unsigned long Bof3NativeSeqCount(void)
{
    return (unsigned long)(sizeof(D_80148A50) / SS_SEQ_TABSIZ);
}
