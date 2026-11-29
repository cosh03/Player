/* RPG Pocket retro launcher: chain-load a RetroArch PSP core with a ROM.
 * Shared by the standalone loader EBOOT and the EasyRPG launcher build. */
#ifndef RPGP_LAUNCH_H
#define RPGP_LAUNCH_H
#ifdef __cplusplus
extern "C" {
#endif

#define RPGP_RA_DIR "ms0:/PSP/GAME/RetroArch"

/* Core name for a ROM kind ("gba", "gb", "gbc", "nes"); NULL if unknown. */
const char *rpgp_core_for_kind(const char *kind);

/* Starts <ra_dir>/cores/<core>_libretro.PBP with argv
 *   [0] <ra_dir>/EBOOT.PBP   (RetroArch uses its folder for cwd, CORES/ and kernel_functions.prx)
 *   [1] <rom>                (content path)
 *   [2] <ret>                (optional: EBOOT to start when RetroArch quits; RPG Pocket cores only)
 * ra_dir NULL = RPGP_RA_DIR, ret NULL/"" = back to the XMB.
 * Only returns on failure: writes a plain-language message to err. */
int rpgp_chain_core(const char *ra_dir, const char *core, const char *rom,
                    const char *ret, char *err, int errlen);

/* "Run this game, then return" (TUPRP launch protocol): starts <ret> with argv [0] = <ret>,
 * [1] = "tuprp-return=<reason>" (quit | error | home | oom; reason NULL/"" = argv[0] only).
 * kernel_functions.prx is looked for next to <self> (this EBOOT), next to <ret>, then in
 * RPGP_RA_DIR; without it, user-mode sceKernelLoadExec. ret NULL/""/"none"/missing file = -1.
 * Only returns on failure. */
int rpgp_return_to(const char *ret, const char *self, const char *reason);

#ifdef __cplusplus
}
#endif
#endif
