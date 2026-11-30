/* PSPURP (PSP Ultimate Revival Project) launch protocol: return to the launcher when a game quits.
 * kernel_functions.prx handling shared with the standalone retro loader (retro-launcher). */
#ifndef PSPURP_LAUNCH_H
#define PSPURP_LAUNCH_H
#ifdef __cplusplus
extern "C" {
#endif

#define PSPURP_RA_DIR "ms0:/PSP/GAME/RetroArch"

/* "Run this game, then return" (PSPURP launch protocol): starts <ret> with argv [0] = <ret>,
 * [1] = "pspurp-return=<reason>" (quit | error | home | oom; reason NULL/"" = argv[0] only).
 * kernel_functions.prx is looked for next to <self> (this EBOOT), next to <ret>, then in
 * PSPURP_RA_DIR; without it, user-mode sceKernelLoadExec. ret NULL/""/"none"/missing file = -1.
 * Only returns on failure. */
int pspurp_return_to(const char *ret, const char *self, const char *reason);

#ifdef __cplusplus
}
#endif
#endif
