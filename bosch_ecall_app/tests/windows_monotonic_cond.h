#ifndef ECALL_TEST_WINDOWS_MONOTONIC_COND_H
#define ECALL_TEST_WINDOWS_MONOTONIC_COND_H
/* winpthreads accepts realtime condition deadlines only. Adapt the test
 * runtime; production Linux still uses native CLOCK_MONOTONIC conditions. */
#ifdef _WIN32
#include <pthread.h>
#include <time.h>
#include <errno.h>
static int test_condattr_setclock(pthread_condattr_t *attr, clockid_t clock_id)
{
    if (clock_id != CLOCK_MONOTONIC) return EINVAL;
    return pthread_condattr_setclock(attr, CLOCK_REALTIME);
}
static int test_cond_timedwait(pthread_cond_t *cond, pthread_mutex_t *mutex,
                               const struct timespec *deadline)
{
    struct timespec mono, real;
    clock_gettime(CLOCK_MONOTONIC, &mono);
    clock_gettime(CLOCK_REALTIME, &real);
    real.tv_sec += deadline->tv_sec - mono.tv_sec;
    real.tv_nsec += deadline->tv_nsec - mono.tv_nsec;
    if (real.tv_nsec >= 1000000000L) { ++real.tv_sec; real.tv_nsec -= 1000000000L; }
    if (real.tv_nsec < 0) { --real.tv_sec; real.tv_nsec += 1000000000L; }
    return pthread_cond_timedwait(cond, mutex, &real);
}
#define pthread_condattr_setclock test_condattr_setclock
#define pthread_cond_timedwait test_cond_timedwait
#endif
#endif
