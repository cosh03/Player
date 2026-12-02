/* Return-to-launcher chain-load; the kernel_functions stub and prx loading are shared with the
 * standalone retro loader (sibling repo retro-launcher, pspurp_launch.c): keep both in sync. */
#include "pspurp_launch.h"
#include <pspkernel.h>
#include <sys/stat.h>
#include <pspmodulemgr.h>
#include <psploadexec.h>
#include <stdio.h>
#include <string.h>

/* from kernel_functions.prx (RetroArch bootstrap/psp1/kernel_functions_prx):
 * sceKernelLoadExecVSHMs2(fileName, {args, argp, key="game", unk5=0x10000}) in kernel mode */
#ifdef __cplusplus
extern "C"
#endif
void exitspawn_kernel(const char *fileName, SceSize args, void *argp);

/* Import stub for it (what psp-build-exports -s + pspstub.s would generate), inline so the
 * file builds alone in C or C++ without an assembler source. */
__asm__(
	"	.set push\n"
	"	.pushsection .rodata.sceResident, \"a\"\n"
	"	.word 0\n"
	"__stub_modulestr_kernel_functions:\n"
	"	.asciz \"kernel_functions\"\n"
	"	.align 2\n"
	"	.popsection\n"
	"	.pushsection .lib.stub, \"a\", @progbits\n"
	"	.word __stub_modulestr_kernel_functions\n"
	"	.word 0x40090000\n"
	"	.word 0x00010005\n"
	"	.word __stub_idtable_kernel_functions\n"
	"	.word __stub_text_kernel_functions\n"
	"	.popsection\n"
	"	.pushsection .rodata.sceNid, \"a\"\n"
	"__stub_idtable_kernel_functions:\n"
	"	.word 0xC2E1F88E\n"
	"	.popsection\n"
	"	.pushsection .sceStub.text, \"ax\", @progbits\n"
	"__stub_text_kernel_functions:\n"
	"	.set noreorder\n"
	"	.globl exitspawn_kernel\n"
	"	.type exitspawn_kernel, @function\n"
	"	.ent exitspawn_kernel, 0\n"
	"exitspawn_kernel:\n"
	"	jr $ra\n"
	"	nop\n"
	"	.end exitspawn_kernel\n"
	"	.size exitspawn_kernel, .-exitspawn_kernel\n"
	"	.popsection\n"
	"	.set pop\n");

/* libc stat, not sceIoGetstat: a direct IoFileMgrForUser call from the engine would split that
 * library's import stubs (see EasyRPG builds/psp/check-imports.py) */
static int exists(const char *p) {
	struct stat st;
	return stat(p, &st) == 0;
}

static int prx_loaded = 0;

/* Loads kernel_functions.prx into the kernel partition (as RetroArch does with
 * pspSdkLoadStartModule(prx, PSP_MEMORY_PARTITION_KERNEL)); once per run. */
static int load_prx(const char *prx) {
	SceKernelLMOption opt;
	int id;
	if (prx_loaded) return 0;
	memset(&opt, 0, sizeof opt);
	opt.size = sizeof opt;
	opt.mpidtext = opt.mpiddata = 1; /* kernel partition */
	opt.access = 1;
	id = sceKernelLoadModule(prx, 0, &opt);
	if (id >= 0) {
		int st = 0;
		id = sceKernelStartModule(id, (int)strlen(prx) + 1, (void *)prx, &st, NULL);
	}
	if (id >= 0) prx_loaded = 1;
	return id;
}

/* "<folder of path>/kernel_functions.prx" */
static void prx_next_to(const char *path, char *out, int outlen) {
	const char *slash = path ? strrchr(path, '/') : NULL;
	if (!slash) { out[0] = 0; return; }
	snprintf(out, outlen, "%.*s/kernel_functions.prx", (int)(slash - path), path);
}

int pspurp_return_to(const char *ret, const char *self, const char *reason) {
	static char prx[3][256];
	static char argp[512];
	int i, n;
	if (!ret || !*ret || !strcmp(ret, "none") || !exists(ret)) return -1;
	prx_next_to(self, prx[0], sizeof prx[0]);
	prx_next_to(ret, prx[1], sizeof prx[1]);
	snprintf(prx[2], sizeof prx[2], "%s/kernel_functions.prx", PSPURP_RA_DIR);
	/* argv[0] = the EBOOT itself, argv[1] = "pspurp-return=<reason>": the launcher starts on its home
	 * screen and knows it was returned to (it then ignores a leftover HOME exit request) */
	n = snprintf(argp, sizeof argp, "%s", ret) + 1;
	if (reason && *reason)
		n += snprintf(argp + n, sizeof argp - n, "pspurp-return=%s", reason) + 1;
	if (n > (int)sizeof argp) return -1;
	for (i = 0; i < 3 && !prx_loaded; ++i) {
		if (prx[i][0] && exists(prx[i]) && load_prx(prx[i]) >= 0)
			printf("pspurp: loaded %s\n", prx[i]);
	}
	printf("pspurp: return to %s (%s)\n", ret, prx_loaded ? "kernel_functions" : "sceKernelLoadExec");
	if (prx_loaded)
		exitspawn_kernel(ret, n, argp);
	/* no helper (or it returned): user-mode LoadExec, allowed for ms0: EBOOTs on some CFWs */
	{
		struct SceKernelLoadExecParam param;
		memset(&param, 0, sizeof param);
		param.size = sizeof param;
		param.args = n;
		param.argp = argp;
		param.key = NULL;
		sceKernelLoadExec(ret, &param);
	}
	return -2;
}
