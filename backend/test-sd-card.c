/* File-only harness: run the production builder with a privately built native
 * mcopy, leaving every production path and target command unchanged. */
#define execv test_execv
#define main odr_sd_main
#include "sd-card.c"
#undef main
#undef execv
extern int execv(const char *, char *const []);
int test_execv(const char *path, char *const args[])
{
	const char *mcopy = getenv("ODR_TEST_MCOPY");
	if (!strcmp(path, "/usr/bin/mcopy") && mcopy && *mcopy) path = mcopy;
	return execv(path, args);
}
int main(int argc, char **argv) { return odr_sd_main(argc, argv); }
