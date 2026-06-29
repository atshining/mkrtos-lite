
#define HEAP_SIZE  (1024 * 20)
#define STACK_SIZE (1024 * 4)

#if defined(__GNUC__)
#define HEAP_ATTR  __attribute__((__section__(".bss.heap")))
#define STACK_ATTR __attribute__((__section__(".bss.stack")))
#endif

__attribute__((used)) HEAP_ATTR static char _____heap_____[HEAP_SIZE];
__attribute__((used)) STACK_ATTR static char _____stack_____[STACK_SIZE];
