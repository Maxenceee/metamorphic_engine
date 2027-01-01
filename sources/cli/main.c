#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "metamorph.h"

static void
print_usage(const char *prog)
{
	fprintf(stderr, "Metamorphic Engine v%d.%d.%d (libmetamorph)\n",
	        METAMORPH_VERSION_MAJOR, METAMORPH_VERSION_MINOR, METAMORPH_VERSION_PATCH);
	fprintf(stderr, "Usage:\n");
	fprintf(stderr, "  %s <input_bin> <output_bin> [options]\n\n", prog);
	fprintf(stderr, "Options:\n");
	fprintf(stderr, "  -q, --quiet       Disable verbose CFG/liveness/mutation output\n");
	fprintf(stderr, "  --seed <N>        Set RNG seed (default: current time)\n");
	fprintf(stderr, "  --no-rename       Disable register renaming pass\n");
	fprintf(stderr, "  --no-sub          Disable instruction substitution pass\n");
	fprintf(stderr, "  --no-reord        Disable instruction reordering pass\n");
	fprintf(stderr, "  --no-junk         Disable dead-code insertion pass\n");
	fprintf(stderr, "  -h, --help        Show this help message\n");
}

int
main(int argc, char **argv)
{
	MetaOptions opts = meta_default_options();
	opts.verbose = true;

	const char *input_path = NULL;
	const char *output_path = NULL;

	for (int i = 1; i < argc; i++)
	{
		if (strcmp(argv[i], "--quiet") == 0 || strcmp(argv[i], "-q") == 0)
			opts.verbose = false;
		else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
			opts.seed = (uint32_t)strtoul(argv[++i], NULL, 10);
		else if (strcmp(argv[i], "--no-rename") == 0)
			opts.enable_renaming = false;
		else if (strcmp(argv[i], "--no-sub") == 0)
			opts.enable_substitution = false;
		else if (strcmp(argv[i], "--no-reord") == 0)
			opts.enable_reordering = false;
		else if (strcmp(argv[i], "--no-junk") == 0)
			opts.enable_dead_code = false;
		else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
		{
			print_usage(argv[0]);
			return 0;
		}
		else if (!input_path)
			input_path = argv[i];
		else if (!output_path)
			output_path = argv[i];
		else
		{
			print_usage(argv[0]);
			return 1;
		}
	}

	if (!input_path || !output_path)
	{
		print_usage(argv[0]);
		return 1;
	}

	char err[256] = {0};
	MetaStatus st = meta_mutate_file(input_path, output_path, &opts, err, sizeof(err));
	if (st != META_OK)
	{
		fprintf(stderr, "[-] Error (%s): %s\n", meta_status_string(st), err);
		return 1;
	}
	return 0;
}
