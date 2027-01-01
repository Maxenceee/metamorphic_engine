#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "metamorph.h"
#include "payload/payload.h"

typedef uint64_t (*payload_func_t)(void);

static int
run_builtin_selftest(const MetaOptions *base_opts)
{
	payload_func_t orig_func = (payload_func_t)wd_payload;
	printf("Payload located at: %p\n", (void*)orig_func);
	printf("Executing original payload...\n");
	uint64_t orig_result = orig_func();
	printf("Original payload returned: 0x%016llx\n", (unsigned long long)orig_result);

	MetaOptions opts = *base_opts;
	opts.fit_in_place = false;
	opts.format = META_FORMAT_RAW_CODE;

	MetaResult gen1 = meta_mutate_code(wd_payload, wd_payload_size, &opts);
	if (gen1.status != META_OK)
	{
		fprintf(stderr, "[-] Gen-1 mutation failed: %s\n", gen1.error_msg);
		return 1;
	}

	printf("\nExecuting Gen-1 mutated payload at %p...\n", (void*)gen1.data);
	payload_func_t gen1_func = (payload_func_t)gen1.data;
	uint64_t gen1_result = gen1_func();
	printf("Gen-1 mutated payload returned: 0x%016llx\n", (unsigned long long)gen1_result);

	if (orig_result != gen1_result)
	{
		fprintf(stderr, "[-] VERIFICATION FAILED: orig=0x%llx != gen1=0x%llx\n",
		        (unsigned long long)orig_result, (unsigned long long)gen1_result);
		meta_free_result(&gen1);
		return 1;
	}
	printf("[+] VERIFICATION PASSED: Gen-1 output matches original!\n");

	printf("\n----------- Starting Gen-2 Mutation -----------\n");
	opts.seed = (opts.seed != 0) ? (opts.seed + 1) : (uint32_t)time(NULL) + 1;
	MetaResult gen2 = meta_mutate_code(gen1.data, gen1.size, &opts);
	if (gen2.status != META_OK)
	{
		fprintf(stderr, "[-] Gen-2 mutation failed: %s\n", gen2.error_msg);
		meta_free_result(&gen1);
		return 1;
	}

	payload_func_t gen2_func = (payload_func_t)gen2.data;
	uint64_t gen2_result = gen2_func();
	printf("Gen-2 mutated payload returned: 0x%016llx\n", (unsigned long long)gen2_result);

	if (orig_result != gen2_result)
	{
		fprintf(stderr, "[-] VERIFICATION FAILED: orig=0x%llx != gen2=0x%llx\n",
		        (unsigned long long)orig_result, (unsigned long long)gen2_result);
		meta_free_result(&gen2);
		meta_free_result(&gen1);
		return 1;
	}
	printf("[+] VERIFICATION PASSED: Gen-2 output matches original!\n");

	meta_free_result(&gen2);
	meta_free_result(&gen1);
	return 0;
}

static void
print_usage(const char *prog)
{
	fprintf(stderr, "Metamorphic Engine v%d.%d.%d (libmetamorph)\n",
	        METAMORPH_VERSION_MAJOR, METAMORPH_VERSION_MINOR, METAMORPH_VERSION_PATCH);
	fprintf(stderr, "Usage:\n");
	fprintf(stderr, "  %s                                      Run built-in payload self-test\n", prog);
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

	if (!input_path)
		return run_builtin_selftest(&opts);

	if (!output_path)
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
