# Green Thread Implementation (Userspace Thread)
Basically just userspace threads with a simple round-robin scheduler to run these threads on a single OS thread.
Implemented with various functions from `ucontext.h`, which allows suspension of code execution and manual context switch

![diagram](diagram.png)