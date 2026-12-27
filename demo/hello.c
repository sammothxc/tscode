/* A small program to try tscode on */
#include <stdio.h>
#include <stdlib.h>

#define GREETING "Hello from ELKS"
#define TIMES 3

static int twice(int n)
{
	return n * 2;	/* easy */
}

int main(int argc, char **argv)
{
	int i;

	for (i = 0; i < TIMES; i++)
		printf("%s, line %d\n", GREETING, twice(i));
	if (argc > 1) {
		printf("You said: %s\n", argv[1]);
		return 1;
	}
	return 0;
}
