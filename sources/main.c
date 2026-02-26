#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <string.h>
#include <time.h>
#include "meta.h"
#include "payload/payload.h"
#include "analysis/analysis.h"

typedef void(*payload_func_t)(void);

void
print_header(void)
{
	printf("\n%s\n", MT_PHOENIX);
	printf("%*s%s\n\n", 5, "", "Metamorphic Engine");
}

int
main(void)
{
	srand((unsigned int)time(NULL));

	payload_func_t func = (payload_func_t)wd_payload;
	printf("\nExecuting payload...\n");
	func();

	print_header();

	printf("Metamorphic Engine - Payload Analysis\n");
	printf("Using payload located at: %p\n", wd_payload);
	printf("Payload size: %llu bytes\n", wd_payload_size);

	analyze_payload(wd_payload, wd_payload_size);

	return 0;
}