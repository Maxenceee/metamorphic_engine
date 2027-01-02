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
	fprintf(stderr, "  -q, --quiet       Disable all output\n");
	fprintf(stderr, "  --show-cfg        Show initial Control Flow Graph\n");
	fprintf(stderr, "  --show-regs       Show Register Usage Analysis\n");
	fprintf(stderr, "  --show-muts       Show per-block mutation trace\n");
	fprintf(stderr, "  --show-diff       Show Mutated Control Flow Graph diff\n");
	fprintf(stderr, "  --log-all         Show all analysis and mutation sections\n");
	fprintf(stderr, "  --no-banner       Hide ASCII banner\n");
	fprintf(stderr, "  --seed <N>        Set RNG seed (default: current time)\n");
	fprintf(stderr, "  --rate <0-100>    Mutation intensity percentage (default: 100)\n");
	fprintf(stderr, "  --stats           Print mutation statistics summary\n");
	fprintf(stderr, "  --no-rename       Disable register renaming pass\n");
	fprintf(stderr, "  --no-sub          Disable instruction substitution pass\n");
	fprintf(stderr, "  --no-reord        Disable instruction reordering pass\n");
	fprintf(stderr, "  --no-junk         Disable dead-code insertion pass\n");
	fprintf(stderr, "  -h, --help        Show this help message\n");
}

static void
print_stats(const MetaStats *s)
{
	printf("\n--- Mutation Stats ---\n");
	printf("  Functions : %zu total | %zu mutated | %zu reverted\n",
	       s->functions_total, s->functions_mutated, s->functions_reverted);
	printf("  Blocks    : %zu\n", s->blocks_total);
	printf("  Renames   : %zu\n", s->regs_renamed);
	printf("  Substs    : %zu\n", s->instrs_substituted);
	printf("  Reorders  : %zu\n", s->instrs_reordered);
	printf("  Junk      : %zu\n", s->junk_inserted);
	printf("  Code size : %zu -> %zu bytes\n", s->original_code_size, s->mutated_code_size);
}

int
main(int argc, char **argv)
{
	MetaOptions opts = meta_default_options();
	opts.verbose = true;
	bool show_stats = false;

	const char *input_path = NULL;
	const char *output_path = NULL;

	for (int i = 1; i < argc; i++)
	{
		if (strcmp(argv[i], "--quiet") == 0 || strcmp(argv[i], "-q") == 0)
		{
			opts.verbose = false;
		}
		else if (strcmp(argv[i], "--show-cfg") == 0)
		{
			opts.log_flags |= META_LOG_CFG;
		}
		else if (strcmp(argv[i], "--show-regs") == 0)
		{
			opts.log_flags |= META_LOG_REGISTERS;
		}
		else if (strcmp(argv[i], "--show-muts") == 0)
		{
			opts.log_flags |= META_LOG_MUTATIONS;
		}
		else if (strcmp(argv[i], "--show-diff") == 0)
		{
			opts.log_flags |= META_LOG_MUTATED_CFG;
		}
		else if (strcmp(argv[i], "--no-banner") == 0)
		{
			opts.log_flags &= ~META_LOG_BANNER;
		}
		else if (strcmp(argv[i], "--log-all") == 0)
		{
			opts.log_flags = META_LOG_ALL;
		}
		else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
		{
			opts.seed = (uint32_t)strtoul(argv[++i], NULL, 10);
		}
		else if (strcmp(argv[i], "--rate") == 0 && i + 1 < argc)
		{
			unsigned long r = strtoul(argv[++i], NULL, 10);
			opts.mutation_rate = (uint8_t)(r > 100 ? 100 : r);
		}
		else if (strcmp(argv[i], "--stats") == 0)
		{
			show_stats = true;
		}
		else if (strcmp(argv[i], "--no-rename") == 0)
		{
			opts.enable_renaming = false;
		}
		else if (strcmp(argv[i], "--no-sub") == 0)
		{
			opts.enable_substitution = false;
		}
		else if (strcmp(argv[i], "--no-reord") == 0)
		{
			opts.enable_reordering = false;
		}
		else if (strcmp(argv[i], "--no-junk") == 0)
		{
			opts.enable_dead_code = false;
		}
		else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
		{
			print_usage(argv[0]);
			return 0;
		}
		else if (!input_path)
		{
			input_path = argv[i];
		}
		else if (!output_path)
		{
			output_path = argv[i];
		}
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

	MetaStats stats = {0};
	char err[256] = {0};
	MetaStatus st = meta_mutate_file_ex(input_path, output_path, &opts, &stats, err, sizeof(err));
	if (st != META_OK)
	{
		fprintf(stderr, "[-] Error (%s): %s\n", meta_status_string(st), err);
		return 1;
	}

	if (show_stats)
	{
		print_stats(&stats);
	}

	return 0;
}
