/**
 * @file pthread_barrier.c
 * @brief pthread 屏障 — 纯用户态实现 (mutex + cond + generation counter)
 *
 * generation counter 解决复用竞态:
 *   每个线程在 wait() 入口记住当前 generation, 等待 generation 变化后返回.
 *   最后到达的线程递增 generation 并 broadcast, 确保所有等待线程安全退出,
 *   且不受下一轮 waiting 计数干扰.
 */

#include <pthread.h>

int pthread_barrier_init(pthread_barrier_t *barrier,
                         const void *attr, unsigned count)
{
    (void)attr;
    if (!barrier || count == 0) return EINVAL;

    barrier->count      = (int)count;
    barrier->waiting    = 0;
    barrier->generation = 0;
    pthread_mutex_init(&barrier->mutex, NULL);
    pthread_cond_init(&barrier->cond, NULL);
    return 0;
}

int pthread_barrier_destroy(pthread_barrier_t *barrier)
{
    if (!barrier) return EINVAL;
    pthread_mutex_destroy(&barrier->mutex);
    pthread_cond_destroy(&barrier->cond);
    return 0;
}

int pthread_barrier_wait(pthread_barrier_t *barrier)
{
    unsigned int gen;

    if (!barrier) return EINVAL;

    pthread_mutex_lock(&barrier->mutex);

    /* 记住到达时的轮次 — 后续等待 generation 变化即安全返回 */
    gen = barrier->generation;
    barrier->waiting++;

    if (barrier->waiting >= barrier->count) {
        barrier->waiting = 0;
        barrier->generation++;       /* 进入下一轮, 唤醒所有等待者 */
        pthread_cond_broadcast(&barrier->cond);
        pthread_mutex_unlock(&barrier->mutex);
        return PTHREAD_BARRIER_SERIAL_THREAD;
    }

    /* 等待 generation 变化 — 即使下一轮已开始, 本线程也能正确退出 */
    while (barrier->generation == gen)
        pthread_cond_wait(&barrier->cond, &barrier->mutex);

    pthread_mutex_unlock(&barrier->mutex);
    return 0;
}
