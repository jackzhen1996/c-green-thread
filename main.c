#include <stdio.h>
#include <unistd.h>

#define _XOPEN_SOURCE
#include <stdlib.h>
#include <ucontext.h>
#include <pthread.h>

// Stack for each green thread
#define STACK_SIZE (64 * 1024)
#define SCHEDULER_MAX_THREADS 10

typedef enum {READY, RUNNING, DONE} thread_state_t;

typedef struct Scheduler Scheduler;
// User-space thread control block
typedef struct ThreadControlBlock;

typedef struct ThreadControlBlock{
    int id;
    // The actual struct where program counter, stack pointer, and resumable context is store
    ucontext_t thread_ctx;
    void (*thread_func)(const int, const Scheduler *, struct ThreadControlBlock *);
    thread_state_t state;
    char *stackHandle;
} ThreadControlBlock;

typedef struct Scheduler{
    ThreadControlBlock **gthread;
    ucontext_t scheduler_ctx;
    int numThreads;
} Scheduler;

typedef void(*ThreadFunc)(int, const Scheduler *schedulerRef, ThreadControlBlock *tcbRef);

// Globals local to OS threads
__thread Scheduler *globalSchedulerRef;
__thread ThreadControlBlock *currentRunningThreadRef;

void yield(const Scheduler *schedulerRef, ThreadControlBlock *tcbRef) {
    // yield from the currently running thread context, resume back to scheduler (main thread context)
    swapcontext(&tcbRef->thread_ctx, &schedulerRef->scheduler_ctx);
}


// Thread workloads
void thread_func_with_iteration(const int id, const Scheduler *schedulerRef, ThreadControlBlock *tcbRef) {
    printf("running in green thread with id %d\n", id);
    for (int i = 0; i < 1000; i ++) {
        if (i > 0 && i % 500 == 0) {
            printf("reached %d in loop in gthread %d, yielding to a different gthread\n", i, id);
            yield(schedulerRef, tcbRef);
        }
    }
    printf("finished iteration in gthread %d \n", id);
}

void thread_func(const int id, const Scheduler *schedulerRef, ThreadControlBlock *tcbRef) {
    printf("running in green thread with id %d\n", id);

    printf("doing alot work 1 in green thread with id %d\n", id);
    yield(schedulerRef, tcbRef);

    printf("doing alot work 2 in green thread with id %d\n", id);
    yield(schedulerRef, tcbRef);

    printf("finished running in green thread with id %d\n", id);
}

// Use this to modify the actual state of the thread local globals
void trampoline() {
    ThreadControlBlock *currentTcb = currentRunningThreadRef;

    currentTcb->state = RUNNING;
    currentTcb->thread_func(currentTcb->id, globalSchedulerRef, currentTcb);
    currentTcb->state = DONE;
}

ThreadControlBlock *CreateTcb(int id, ThreadControlBlock *ref, Scheduler *schedulerRef) {
    char *stack = malloc(STACK_SIZE);

    ref->id = id;
    ref->state = READY;
    // This could be whatever function we want the green threads to execute
    ref->thread_func = thread_func;
    ref->stackHandle = stack;

    // getContext and makeContext on the actual TCB struct
    getcontext(&ref->thread_ctx);
    ref->thread_ctx.uc_stack.ss_sp = stack;
    ref->thread_ctx.uc_stack.ss_size = STACK_SIZE;
    // Thread context to resume to
    ref->thread_ctx.uc_link = &schedulerRef->scheduler_ctx;
    makecontext(&ref->thread_ctx, trampoline, 0);

    return ref;
}

ThreadControlBlock *CreateTcbWithFunc(int id, ThreadControlBlock *ref, Scheduler *schedulerRef, ThreadFunc threadFunc) {
    char *stack = malloc(STACK_SIZE);

    ref->id = id;
    ref->state = READY;
    // This could be whatever function we want the green threads to execute
    ref->thread_func = threadFunc;
    ref->stackHandle = stack;

    // getContext and makeContext on the actual TCB struct
    getcontext(&ref->thread_ctx);
    ref->thread_ctx.uc_stack.ss_sp = stack;
    ref->thread_ctx.uc_stack.ss_size = STACK_SIZE;
    // Thread context to resume to
    ref->thread_ctx.uc_link = &schedulerRef->scheduler_ctx;
    makecontext(&ref->thread_ctx, trampoline, 0);

    return ref;
}

Scheduler *CreateScheduler() {
    Scheduler *schedulerRef = malloc(sizeof(Scheduler));
    ucontext_t newSchedulerCtx = {};
    Scheduler newScheduler = {.scheduler_ctx = newSchedulerCtx};
    *schedulerRef = newScheduler;
    return schedulerRef;
}

Scheduler *CreateSchedulerWithSize(int numThreads) {
    Scheduler *schedulerRef = malloc(sizeof(Scheduler));
    ucontext_t newSchedulerCtx = {};
    Scheduler newScheduler = {.scheduler_ctx = newSchedulerCtx};
    // Just allocate space for more threads not actually creating threads
    newScheduler.gthread = malloc(numThreads * sizeof(ThreadControlBlock*));
    *schedulerRef = newScheduler;
    return schedulerRef;
}


// Attach this to every OS thread
// Basically picks a free thread and let it run its function, until the thread decides to yield back control to main
// thread, at that point, go find the next free thread. Thus achieving concurrency
void RunRoundRobinScheduler(Scheduler *schedulerRef) {
    int i = 0;
    int numThreads = schedulerRef->numThreads;

    while (numThreads > 0) {
        if (i == schedulerRef->numThreads) {
            i = 0;
        }

        ThreadControlBlock *t = schedulerRef->gthread[i];
        if (t->state == DONE) {
            i ++;
            continue;
        }

        currentRunningThreadRef = t;
        // Pause execution of main thread, context switch/resume to this particular thread's execution, if the execution
        // was not done already
        swapcontext(&schedulerRef->scheduler_ctx, &t->thread_ctx);

        // Basically this is main thread
        // printf("back to scheduler context\n");
        if (t->state == DONE) {
            numThreads -= 1;
        }
        i ++;
    }

    // all threads done executing, clean up heap
    for (int j = 0; j < schedulerRef->numThreads; j ++) {
        free(schedulerRef->gthread[j]->stackHandle);
        free(schedulerRef->gthread[j]);
    }
    free(schedulerRef->gthread);
}

void CreateThreads(Scheduler *schedulerRef, int numThreads) {
    schedulerRef->gthread = malloc(numThreads * sizeof(ThreadControlBlock*));
    for (int i = 0; i < numThreads; i++) {
        schedulerRef->gthread[i] = malloc(sizeof(ThreadControlBlock));
        // directly use the heap referenced gthread pointer, no copying is allowed here
        CreateTcb(i, schedulerRef->gthread[i], schedulerRef);
        schedulerRef->numThreads += 1;
    }
}

ThreadControlBlock* CreateSingleGthread(ThreadFunc threadFunc) {
    int numThreads = globalSchedulerRef->numThreads;
    int nextThreadIndex = numThreads;

    globalSchedulerRef->gthread[nextThreadIndex] = malloc(sizeof(ThreadControlBlock));
    CreateTcbWithFunc(nextThreadIndex, globalSchedulerRef->gthread[nextThreadIndex], globalSchedulerRef, threadFunc);
    globalSchedulerRef->numThreads += 1;

    return globalSchedulerRef->gthread[nextThreadIndex];
}

void* SetupSchedulerAndThreads(void* numThreads) {
    Scheduler *s = CreateScheduler();
    globalSchedulerRef = s;
    CreateThreads(s, (int)numThreads);
    RunRoundRobinScheduler(s);
    // Free scheduler here from heap
    free(s);
}


int main(void) {
    // pthread_t t1, t2;

    // Parallel OS thread scheduling
    // Green threads context switching in each of the OS threads
    // pthread_create(&t1, NULL, SetupSchedulerAndThreads, (void*)2);
    // pthread_create(&t2, NULL, SetupSchedulerAndThreads, (void*)3);

    // pthread_join(t1, NULL);
    // pthread_join(t2, NULL);

    // Single OS thread scheduling/concurrent executions
    Scheduler *s = CreateSchedulerWithSize(10);
    globalSchedulerRef = s;

    ThreadControlBlock *t1 = CreateSingleGthread(thread_func_with_iteration);
    ThreadControlBlock *t2  = CreateSingleGthread(thread_func);

    RunRoundRobinScheduler(s);

    free(s);
    return 0;
}