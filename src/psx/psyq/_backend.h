/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_BACKEND_H
#define PSYQ_BACKEND_H

/* The one place that names the PsyQ provider. Port code and the game use the
 * PsxBackend_* names; each maps here to the symbol the provider (PsyZ today)
 * exports or expects. Changing provider means changing this file. */

#define PsxBackend_AudioDestroy               Psyz_AudioDestroy
#define PsxBackend_AudioInit                  Psyz_AudioInit
#define PsxBackend_AudioIsPaused              Psyz_AudioIsPaused
#define PsxBackend_AudioLock                  Psyz_AudioLock
#define PsxBackend_AudioPause                 Psyz_AudioPause
#define PsxBackend_AudioUnlock                Psyz_AudioUnlock
#define PsxBackend_AudioUnpause               Psyz_AudioUnpause
#define PsxBackend_CdPullSamples              Psyz_CdPullSamples
#define PsxBackend_GteCommand                 Psyz_GteCommand
#define PsxBackend_GteDataRead                Psyz_GteDataRead
#define PsxBackend_GteDataWrite               Psyz_GteDataWrite
#define PsxBackend_GteLdv0                    Psyz_GteLdv0
#define PsxBackend_GteRtv0                    Psyz_GteRtv0
#define PsxBackend_GteStlvnl                  Psyz_GteStlvnl
#define PsxBackend_GteStsv                    Psyz_GteStsv
#define PsxBackend_KernelDmaComplete          Psyz_KernelDmaComplete
#define PsxBackend_KernelPoll                 Psyz_KernelPoll
#define PsxBackend_KernelPost                 Psyz_KernelPost
#define PsxBackend_KernelRaise                Psyz_KernelRaise
#define PsxBackend_KernelVBlank               Psyz_KernelVBlank
#define PsxBackend_OverlayDestroyCB           Psyz_OverlayDestroyCB
#define PsxBackend_OverlayEvent_SDL3          Psyz_OverlayEvent_SDL3
#define PsxBackend_OverlayFrameCB             Psyz_OverlayFrameCB
#define PsxBackend_OverlayInit_SDL3GPU        Psyz_OverlayInit_SDL3GPU
#define PsxBackend_OverlayRender_SDL3GPU      Psyz_OverlayRender_SDL3GPU
#define PsxBackend_PadsGet                    Psyz_PadsGet
#define PsxBackend_PadsPoll                   Psyz_PadsPoll
#define PsxBackend_PadsSet                    Psyz_PadsSet
#define PsxBackend_QuitRequested              Psyz_QuitRequested
#define PsxBackend_SetTitle                   Psyz_SetTitle
#define PsxBackend_SetVSyncCb                 Psyz_SetVSyncCb
#define PsxBackend_SpuActiveVoiceCount        Psyz_SpuActiveVoiceCount
#define PsxBackend_SpuBindExternalRegs        Psyz_SpuBindExternalRegs
#define PsxBackend_SpuCaptureSnapshot         Psyz_SpuCaptureSnapshot
#define PsxBackend_SpuFifoWrite               Psyz_SpuFifoWrite
#define PsxBackend_SpuFifoWriteBulk           Psyz_SpuFifoWriteBulk
#define PsxBackend_SpuFlushCdRing             Psyz_SpuFlushCdRing
#define PsxBackend_SpuGetRam                  Psyz_SpuGetRam
#define PsxBackend_SpuGetTransferAddr         Psyz_SpuGetTransferAddr
#define PsxBackend_SpuInit                    Psyz_SpuInit
#define PsxBackend_SpuMemRead                 Psyz_SpuMemRead
#define PsxBackend_SpuMemWrite                Psyz_SpuMemWrite
#define PsxBackend_SpuPullSamples             Psyz_SpuPullSamples
#define PsxBackend_SpuRead                    Psyz_SpuRead
#define PsxBackend_SpuReset                   Psyz_SpuReset
#define PsxBackend_SpuRestoreSnapshot         Psyz_SpuRestoreSnapshot
#define PsxBackend_SpuSetTransferAddr         Psyz_SpuSetTransferAddr
#define PsxBackend_SpuSnapshotSize            Psyz_SpuSnapshotSize
#define PsxBackend_SpuWrite                   Psyz_SpuWrite
#define PsxBackend_VideoAllocCapturedFrame    Psyz_VideoAllocCapturedFrame
#define PsxBackend_VideoAllocVramDump         Psyz_VideoAllocVramDump
#define PsxBackend_VideoGetAnchor             Psyz_VideoGetAnchor
#define PsxBackend_VideoGetAspectMode         Psyz_VideoGetAspectMode
#define PsxBackend_VideoGetDisplaySize        Psyz_VideoGetDisplaySize
#define PsxBackend_VideoGetDitheringMode      Psyz_VideoGetDitheringMode
#define PsxBackend_VideoGetDrawArea           Psyz_VideoGetDrawArea
#define PsxBackend_VideoGetInternalResolution Psyz_VideoGetInternalResolution
#define PsxBackend_VideoGetVsyncMode          Psyz_VideoGetVsyncMode
#define PsxBackend_VideoSetAnchor             Psyz_VideoSetAnchor
#define PsxBackend_VideoSetAspectMode         Psyz_VideoSetAspectMode
#define PsxBackend_VideoSetDitheringMode      Psyz_VideoSetDitheringMode
#define PsxBackend_VideoSetInternalResolution Psyz_VideoSetInternalResolution
#define PsxBackend_VideoSetResolution         Psyz_VideoSetResolution
#define PsxBackend_VideoSetVsyncMode          Psyz_VideoSetVsyncMode
#define PsxBackend_VideoSimulateDisplay       Psyz_VideoSimulateDisplay
#define PsxBackend_VideoStats                 Psyz_VideoStats
#define PsxBackend_VideoVSync                 Psyz_VideoVSync

#define PsxBackend_Close                      psyz_close
#define PsxBackend_InitPad                    psyz_InitPAD
#define PsxBackend_Ioctl                      psyz_ioctl
#define PsxBackend_Log                        psyz_log
#define PsxBackend_Lseek                      psyz_lseek
#define PsxBackend_Open                       psyz_open
#define PsxBackend_Read                       psyz_read
#define PsxBackend_Write                      psyz_write

#endif
