/* Phosphor — tiny portable threading shim (Win32 SRW locks / condition variables, or pthreads). */
#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <process.h>

typedef SRWLOCK ph_mutex;
typedef CONDITION_VARIABLE ph_cond;
typedef HANDLE ph_thread;
#define PH_MUTEX_INIT SRWLOCK_INIT

static inline void ph_mutex_init(ph_mutex *m) { InitializeSRWLock(m); }
static inline void ph_mutex_destroy(ph_mutex *m) { (void)m; }
static inline void ph_mutex_lock(ph_mutex *m) { AcquireSRWLockExclusive(m); }
static inline void ph_mutex_unlock(ph_mutex *m) { ReleaseSRWLockExclusive(m); }
/* 1 when the lock was taken */
static inline int ph_mutex_trylock(ph_mutex *m) { return TryAcquireSRWLockExclusive(m) != 0; }
static inline void ph_cond_init(ph_cond *c) { InitializeConditionVariable(c); }
static inline void ph_cond_destroy(ph_cond *c) { (void)c; }
static inline void ph_cond_wait(ph_cond *c, ph_mutex *m) { SleepConditionVariableSRW(c, m, INFINITE, 0); }
static inline void ph_cond_signal(ph_cond *c) { WakeConditionVariable(c); }

typedef struct {
	void *(*fn)(void *);
	void *arg;
} ph__thread_start;

static unsigned __stdcall ph__thread_tramp(void *p)
{
	ph__thread_start st = *(ph__thread_start *)p;
	HeapFree(GetProcessHeap(), 0, p);
	st.fn(st.arg);
	return 0;
}

/* returns 1 on success */
static inline int ph_thread_create(ph_thread *t, void *(*fn)(void *), void *arg)
{
	ph__thread_start *st = HeapAlloc(GetProcessHeap(), 0, sizeof(*st));
	if (!st)
		return 0;
	st->fn = fn;
	st->arg = arg;
	*t = (HANDLE)_beginthreadex(NULL, 0, ph__thread_tramp, st, 0, NULL);
	if (!*t) {
		HeapFree(GetProcessHeap(), 0, st);
		return 0;
	}
	return 1;
}
static inline void ph_thread_join(ph_thread t)
{
	WaitForSingleObject(t, INFINITE);
	CloseHandle(t);
}
static inline void ph_thread_detach(ph_thread t) { CloseHandle(t); }

#else
#include <pthread.h>

typedef pthread_mutex_t ph_mutex;
typedef pthread_cond_t ph_cond;
typedef pthread_t ph_thread;
#define PH_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER

static inline void ph_mutex_init(ph_mutex *m) { pthread_mutex_init(m, NULL); }
static inline void ph_mutex_destroy(ph_mutex *m) { pthread_mutex_destroy(m); }
static inline void ph_mutex_lock(ph_mutex *m) { pthread_mutex_lock(m); }
static inline void ph_mutex_unlock(ph_mutex *m) { pthread_mutex_unlock(m); }
static inline int ph_mutex_trylock(ph_mutex *m) { return pthread_mutex_trylock(m) == 0; }
static inline void ph_cond_init(ph_cond *c) { pthread_cond_init(c, NULL); }
static inline void ph_cond_destroy(ph_cond *c) { pthread_cond_destroy(c); }
static inline void ph_cond_wait(ph_cond *c, ph_mutex *m) { pthread_cond_wait(c, m); }
static inline void ph_cond_signal(ph_cond *c) { pthread_cond_signal(c); }
static inline int ph_thread_create(ph_thread *t, void *(*fn)(void *), void *arg)
{
	return pthread_create(t, NULL, fn, arg) == 0;
}
static inline void ph_thread_join(ph_thread t) { pthread_join(t, NULL); }
static inline void ph_thread_detach(ph_thread t) { pthread_detach(t); }
#endif
