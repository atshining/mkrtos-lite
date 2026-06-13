#include <test.h>
#include <thread.h>
static void thread_entry(void *arg)
{
    (void)arg;
}
static int thread_create_test(void)
{
    thread_t *th = thread_create_run(1024, 2, thread_entry, NULL);

    TEST_ASSERT(th != NULL, "thread_create_run failed");
    return 0;
}
static test_case_t thread_tests[] = {
    {"thread_create_test", thread_create_test},
};

test_suite_t thread_test_suite = {
    .name = "thread",
    .tests = thread_tests,
    .count = ARRARY_LEN(thread_tests),
};
