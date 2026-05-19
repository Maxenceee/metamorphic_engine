#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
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
	printf("%*s%s\n\n", 4, "", MT_HEADING);
}

int
main(void)
{
	srand((unsigned int)time(NULL));

	payload_func_t func = (payload_func_t)wd_payload;
	printf("Payload located at: %p\n", func);
	printf("Executing payload...\n");
	func();
	printf("The payload execution has returned. Starting analysis...\n");

	print_header();

	analyze_payload(wd_payload, wd_payload_size);

	printf("\nAnalysis complete. Executing mutated payload...\n");
	func();

	return 0;
}