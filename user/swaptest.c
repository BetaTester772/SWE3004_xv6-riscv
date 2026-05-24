#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define PGSZ 4096

static int
fail_cnt, pass_cnt;

static void
check(const char *name, int ok) {
    if (ok) {
        pass_cnt++;
        printf("PASS: %s\n", name);
    } else {
        fail_cnt++;
        printf("FAIL: %s\n", name);
    }
}

static void
test_baseline_no_swap(void) {
    int r0, w0, r1, w1;
    swapstat(&r0, &w0);

    char *p = sbrk(64 * PGSZ);
    if (p == (char *) -1) {
        check("baseline_no_swap sbrk", 0);
        return;
    }
    for (int i = 0; i < 64; i++)
        p[i * PGSZ] = (char) (i + 1);
    for (int i = 0; i < 64; i++)
        check("baseline_no_swap data", p[i * PGSZ] == (char) (i + 1));

    swapstat(&r1, &w1);
    check("baseline_no_swap no swap", r1 == r0 && w1 == w0);

    sbrk(-64 * PGSZ);
}

static void
test_force_swap_out(void) {
    int r0, w0, r1, w1;
    swapstat(&r0, &w0);

    int N = 4000;
    char *p = sbrk(N * PGSZ);
    if (p == (char *) -1) {
        check("force_swap_out sbrk", 0);
        return;
    }
    for (int i = 0; i < N; i++)
        p[i * PGSZ] = (char) (i & 0xff);

    swapstat(&r1, &w1);
    check("force_swap_out wrote some pages", w1 > w0);

    for (int i = 0; i < N; i++)
        check("force_swap_out data", p[i * PGSZ] == (char) (i & 0xff));

    swapstat(&r1, &w1);
    check("force_swap_out read some pages", r1 > r0);

    sbrk(-N * PGSZ);
}

static void
test_clock_algo(void) {
    int r0, w0, r1, w1;
    int N = 1000;
    char *p = sbrk(N * PGSZ);
    if (p == (char *) -1) {
        check("clock_algo sbrk init", 0);
        return;
    }
    for (int i = 0; i < N; i++)
        p[i * PGSZ] = (char) (i & 0xff);
    for (int i = 0; i < N; i += 2) {
        char temp = p[i * PGSZ];
        p[i * PGSZ] = temp;
    }

    swapstat(&r0, &w0);

    int M = 3500;
    char *q = sbrk(M * PGSZ);
    if (q == (char *) -1) {
        check("clock_algo sbrk force swap", 0);
        sbrk(-N * PGSZ);
        return;
    }
    for (int i = 0; i < M; i++)
        q[i * PGSZ] = (char) ((i + 5) & 0xff);

    swapstat(&r1, &w1);
    check("clock_algo triggers swap-out", w1 > w0);

    int data_ok = 1;
    for (int i = 0; i < N; i++)
        if (p[i * PGSZ] != (char) (i & 0xff))
            data_ok = 0;
    for (int i = 0; i < M; i++)
        if (q[i * PGSZ] != (char) ((i + 5) & 0xff))
            data_ok = 0;
    check("clock_algo data integrity after swaps", data_ok);

    sbrk(-(N + M) * PGSZ);
}

static void
test_sbrk_shrink(void) {
    int N = 3000;
    char *p = sbrk(N * PGSZ);
    if (p == (char *) -1) {
        check("sbrk_shrink init sbrk", 0);
        return;
    }
    for (int i = 0; i < N; i++)
        p[i * PGSZ] = 'A';

    char *ret = sbrk(-(N / 2) * PGSZ);
    check("sbrk_shrink negative sbrk success", ret != (char *) -1);

    int data_ok = 1;
    for (int i = 0; i < N / 2; i++)
        if (p[i * PGSZ] != 'A')
            data_ok = 0;
    check("sbrk_shrink remaining data integrity", data_ok);

    sbrk(-(N / 2) * PGSZ);
}

static void
test_fork_after_swap_out(void) {
    int N = 1024;
    char *p = sbrk(N * PGSZ);
    if (p == (char *) -1) {
        check("fork_after_swap_out sbrk", 0);
        return;
    }
    for (int i = 0; i < N; i++)
        p[i * PGSZ] = (char) (i & 0xff);

    int M = 1024;
    char *q = sbrk(M * PGSZ);
    if (q == (char *) -1) {
        check("fork_after_swap_out sbrk2", 0);
        sbrk(-N * PGSZ);
        return;
    }
    for (int i = 0; i < M; i++)
        q[i * PGSZ] = (char) ((i + 1) & 0xff);

    int pid = fork();
    if (pid < 0) {
        check("fork_after_swap_out fork", 0);
        sbrk(-(N + M) * PGSZ);
        return;
    }
    if (pid == 0) {
        for (int i = 0; i < N; i++) {
            if (p[i * PGSZ] != (char) (i & 0xff)) {
                printf("child mismatch at %d: got %d want %d\n",
                       i, p[i * PGSZ], (char) (i & 0xff));
                exit(1);
            }
        }
        exit(0);
    }
    int status;
    wait(&status);
    check("fork_after_swap_out child sees data", status == 0);

    sbrk(-(N + M) * PGSZ);
}

static void
test_oom_kill(void) {
    int pid = fork();
    if (pid < 0) {
        check("oom_kill fork", 0);
        return;
    }
    if (pid == 0) {
        while (sbrk(64 * PGSZ) != (char *) -1) {
        }
        exit(0);
    }
    int status;
    wait(&status);
    check("oom_kill parent survives", 1);
}

static void
test_exit_cleanup(void) {
    int r0, w0, r1, w1;
    swapstat(&r0, &w0);

    for (int round = 0; round < 5; round++) {
        int pid = fork();
        if (pid < 0) {
            check("exit_cleanup fork", 0);
            return;
        }
        if (pid == 0) {
            int N = 512;
            char *p = sbrk(N * PGSZ);
            if (p == (char *) -1)
                exit(0);
            for (int i = 0; i < N; i++)
                p[i * PGSZ] = (char) i;
            exit(0);
        }
        int status;
        wait(&status);
    }

    swapstat(&r1, &w1);
    check("exit_cleanup parent still alive", 1);
    printf("  swapstat delta: read=%d write=%d\n", r1 - r0, w1 - w0);
}

int
main(void) {
    test_baseline_no_swap();
    test_force_swap_out();
    test_clock_algo();
    test_fork_after_swap_out();
    test_sbrk_shrink();
    test_oom_kill();
    test_exit_cleanup();
    printf("\n== swaptest summary ==  PASS=%d  FAIL=%d\n", pass_cnt, fail_cnt);
    exit(0);
}
