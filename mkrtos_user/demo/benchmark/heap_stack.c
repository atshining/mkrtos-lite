/**
 * @file heap_stack.c
 * @brief Benchmark 应用堆栈声明 — 40KB heap / 8KB stack
 */

#define HEAP_SIZE  (1024 * 40)
#define STACK_SIZE (1024 * 8)

#if defined(__CC_ARM)
#define HEAP_ATTR  SECTION("HEAP") __attribute__((zero_init))
#define STACK_ATTR SECTION("STACK") __attribute__((zero_init))
#elif defined(__GNUC__)
#define HEAP_ATTR  __attribute__((__section__(".bss.heap")))
#define STACK_ATTR __attribute__((__section__(".bss.stack")))
#elif defined(__IAR_SYSTEMS_ICC__)
#define HEAP_ATTR
#define STACK_ATTR
#endif

__attribute__((used)) HEAP_ATTR static char _____heap_____[HEAP_SIZE];
__attribute__((used)) STACK_ATTR static char _____stack_____[STACK_SIZE];
