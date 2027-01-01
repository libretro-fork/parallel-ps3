/* cellDaisy: queues between the console's processors, not there yet: each
 * function says it was called (hle_module.h). It is a library in C++, whose
 * functions are exported by what a compiler makes of their names; two
 * compilers made two of each. C89. */

#include "../hle_module.h"

static const struct hle_function_info cellDaisy_functions[] =
{
   HLE_TODO(_ZN4cell5Daisy17LFQueue2PushCloseEPNS0_8LFQueue2EPFiPvjE, "queue=*0x%1x, fpSendSignal=*0x%2x"),
   HLE_TODO(_QN4cell5Daisy17LFQueue2PushCloseEPNS0_8LFQueue2EPFiPvjE, "queue=*0x%1x, fpSendSignal=*0x%2x"),
   HLE_TODO(_ZN4cell5Daisy21LFQueue2GetPopPointerEPNS0_8LFQueue2EPij, "queue=*0x%1x, pPointer=*0x%2x, isBlocking=%3u"),
   HLE_TODO(_QN4cell5Daisy21LFQueue2GetPopPointerEPNS0_8LFQueue2EPij, "queue=*0x%1x, pPointer=*0x%2x, isBlocking=%3u"),
   HLE_TODO(_ZN4cell5Daisy26LFQueue2CompletePopPointerEPNS0_8LFQueue2EiPFiPvjEj, "queue=*0x%1x, pointer=0x%2x, fpSendSignal=*0x%3x, isQueueFull=%4u"),
   HLE_TODO(_QN4cell5Daisy26LFQueue2CompletePopPointerEPNS0_8LFQueue2EiPFiPvjEj, "queue=*0x%1x, pointer=0x%2x, fpSendSignal=*0x%3x, isQueueFull=%4u"),
   HLE_TODO(_ZN4cell5Daisy29LFQueue2HasUnfinishedConsumerEPNS0_8LFQueue2Ej, "queue=*0x%1x, isCancelled=%2u"),
   HLE_TODO(_QN4cell5Daisy29LFQueue2HasUnfinishedConsumerEPNS0_8LFQueue2Ej, "queue=*0x%1x, isCancelled=%2u"),
   HLE_TODO_VOID(_ZN4cell5Daisy16LFQueue2PushOpenEPNS0_8LFQueue2E, "queue=*0x%1x"),
   HLE_TODO_VOID(_QN4cell5Daisy16LFQueue2PushOpenEPNS0_8LFQueue2E, "queue=*0x%1x"),
   HLE_TODO(_ZN4cell5Daisy16LFQueue2PopCloseEPNS0_8LFQueue2EPFiPvjE, "queue=*0x%1x, fpSendSignal=*0x%2x"),
   HLE_TODO(_QN4cell5Daisy16LFQueue2PopCloseEPNS0_8LFQueue2EPFiPvjE, "queue=*0x%1x, fpSendSignal=*0x%2x"),
   HLE_TODO_VOID(_ZN4cell5Daisy15LFQueue2PopOpenEPNS0_8LFQueue2E, "queue=*0x%1x"),
   HLE_TODO_VOID(_QN4cell5Daisy15LFQueue2PopOpenEPNS0_8LFQueue2E, "queue=*0x%1x"),
   HLE_TODO(_ZN4cell5Daisy9_snprintfEPcjPKcz, "buffer=*0x%1x, count=%2u, fmt=*0x%3x, ..."),
   HLE_TODO(_QN4cell5Daisy9_snprintfEPcjPKcz, "buffer=*0x%1x, count=%2u, fmt=*0x%3x, ..."),
   HLE_TODO(_ZN4cell5Daisy4Lock7popOpenEv, "_this=*0x%1x"),
   HLE_TODO(_QN4cell5Daisy4Lock7popOpenEv, "_this=*0x%1x"),
   HLE_TODO(_ZN4cell5Daisy4Lock18getNextHeadPointerEv, "_this=*0x%1x"),
   HLE_TODO(_QN4cell5Daisy4Lock18getNextHeadPointerEv, "_this=*0x%1x"),
   HLE_TODO(_ZN4cell5Daisy4Lock10initializeEj, "_this=*0x%1x, depth=%2u"),
   HLE_TODO(_QN4cell5Daisy4Lock10initializeEj, "_this=*0x%1x, depth=%2u"),
   HLE_TODO(_ZN4cell5Daisy4Lock15completeProduceEj, "_this=*0x%1x, pointer=0x%2x"),
   HLE_TODO(_QN4cell5Daisy4Lock15completeProduceEj, "_this=*0x%1x, pointer=0x%2x"),
   HLE_TODO(_ZN4cell5Daisy4Lock8popCloseEv, "_this=*0x%1x"),
   HLE_TODO(_QN4cell5Daisy4Lock8popCloseEv, "_this=*0x%1x"),
   HLE_TODO(_ZN4cell5Daisy4Lock18getNextTailPointerEv, "_this=*0x%1x"),
   HLE_TODO(_QN4cell5Daisy4Lock18getNextTailPointerEv, "_this=*0x%1x"),
   HLE_TODO(_ZN4cell5Daisy4Lock8pushOpenEv, "_this=*0x%1x"),
   HLE_TODO(_QN4cell5Daisy4Lock8pushOpenEv, "_this=*0x%1x"),
   HLE_TODO(_ZN4cell5Daisy4Lock9pushCloseEv, "_this=*0x%1x"),
   HLE_TODO(_QN4cell5Daisy4Lock9pushCloseEv, "_this=*0x%1x"),
   HLE_TODO(_ZN4cell5Daisy4Lock15completeConsumeEj, "_this=*0x%1x, pointer=0x%2x"),
   HLE_TODO(_QN4cell5Daisy4Lock15completeConsumeEj, "_this=*0x%1x, pointer=0x%2x"),
   HLE_TODO_VOID(_ZN4cell5Daisy22ScatterGatherInterlockC1EPVNS0_16_AtomicInterlockEjPjjh, "_this=*0x%1x, ea=*0x%2x, size=%3u, eaSignal=*0x%4x, fpSendSignal=*0x%5x"),
   HLE_TODO_VOID(_QN4cell5Daisy22ScatterGatherInterlockC1EPVNS0_16_AtomicInterlockEjPjjh, "_this=*0x%1x, ea=*0x%2x, size=%3u, eaSignal=*0x%4x, fpSendSignal=*0x%5x"),
   HLE_TODO_VOID(_ZN4cell5Daisy22ScatterGatherInterlockC2EPVNS0_16_AtomicInterlockEjPjjh, "_this=*0x%1x, ea=*0x%2x, size=%3u, eaSignal=*0x%4x, fpSendSignal=*0x%5x"),
   HLE_TODO_VOID(_QN4cell5Daisy22ScatterGatherInterlockC2EPVNS0_16_AtomicInterlockEjPjjh, "_this=*0x%1x, ea=*0x%2x, size=%3u, eaSignal=*0x%4x, fpSendSignal=*0x%5x"),
   HLE_TODO_VOID(_ZN4cell5Daisy22ScatterGatherInterlockC1EPVNS0_16_AtomicInterlockEjPvPFiS5_jE, "_this=*0x%1x, size=%2u, ids=*0x%3x, numSpus=%4u, spup=%5bu"),
   HLE_TODO_VOID(_QN4cell5Daisy22ScatterGatherInterlockC1EPVNS0_16_AtomicInterlockEjPvPFiS5_jE, "_this=*0x%1x, size=%2u, ids=*0x%3x, numSpus=%4u, spup=%5bu"),
   HLE_TODO_VOID(_QN4cell5Daisy22ScatterGatherInterlockC2EPVNS0_16_AtomicInterlockEjPvPFiS5_jE, "_this=*0x%1x, size=%2u, ids=*0x%3x, numSpus=%4u, spup=%5bu"),
   HLE_TODO_VOID(_ZN4cell5Daisy22ScatterGatherInterlockC2EPVNS0_16_AtomicInterlockEjPvPFiS5_jE, "_this=*0x%1x, size=%2u, ids=*0x%3x, numSpus=%4u, spup=%5bu"),
   HLE_TODO_VOID(_ZN4cell5Daisy22ScatterGatherInterlockD2Ev, "_this=*0x%1x"),
   HLE_TODO_VOID(_QN4cell5Daisy22ScatterGatherInterlockD2Ev, "_this=*0x%1x"),
   HLE_TODO_VOID(_ZN4cell5Daisy22ScatterGatherInterlockD1Ev, "_this=*0x%1x"),
   HLE_TODO_VOID(_QN4cell5Daisy22ScatterGatherInterlockD1Ev, "_this=*0x%1x"),
   HLE_TODO(_ZN4cell5Daisy22ScatterGatherInterlock7releaseEv, "_this=*0x%1x"),
   HLE_TODO(_QN4cell5Daisy22ScatterGatherInterlock7releaseEv, "_this=*0x%1x"),
   HLE_TODO_VOID(_ZN4cell5Daisy22ScatterGatherInterlock21proceedSequenceNumberEv, "_this=*0x%1x"),
   HLE_TODO_VOID(_QN4cell5Daisy22ScatterGatherInterlock21proceedSequenceNumberEv, "_this=*0x%1x"),
   HLE_TODO(_ZN4cell5Daisy22ScatterGatherInterlock5probeEj, "_this=*0x%1x, isBlocking=%2u"),
   HLE_TODO(_QN4cell5Daisy22ScatterGatherInterlock5probeEj, "_this=*0x%1x, isBlocking=%2u")
};

HLE_MODULE(cellDaisy, cellDaisy_functions);
