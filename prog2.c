#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <dlfcn.h>
#include "library.h"

// Заглушки на случай, если dlsym не нашёл символ
static float cos_stub(float a, float dx) {
    (void)a;
    (void)dx;
    return 0.0f;
}

static float pi_stub(int k) {
    (void)k;
    return 0.0f;
}

typedef struct {
    void *handle;
    cos_derivative_func *cos_fn;
    pi_func *pi_fn;
} impl_t;

static void *safe_dlopen(const char *path) {

    void *h = dlopen(path, RTLD_LOCAL | RTLD_NOW);
    if (h == NULL) {
        const char msg[] = "warning: failed to dlopen library\n";
        write(STDERR_FILENO, msg, sizeof(msg) - 1);
    }

    return h;
}

static cos_derivative_func *safe_dlsym_cos(void *handle) {
    cos_derivative_func *fn = dlsym(handle, "cos_derivative");

    if (fn == NULL) {
        const char msg[] = "warning: failed to find cos_derivative\n";
        write(STDERR_FILENO, msg, sizeof(msg) - 1);
        fn = cos_stub;
    }

    return fn;
}

static pi_func *safe_dlsym_pi(void *handle) {
    pi_func *fn = dlsym(handle, "pi");

    if (fn == NULL) {
        const char msg[] = "warning: failed to find pi\n";
        write(STDERR_FILENO, msg, sizeof(msg) - 1);
        fn = pi_stub;
    }

    return fn;
}

static void print_result(const char *label, float value) {
    char buf[256];
    int len = snprintf(buf, sizeof(buf), "%s = %.10f\n", label, value);

    if (len > 0) {
        write(STDOUT_FILENO, buf, (size_t)len);
    }
}

int main(void) {
    /*
     * Массив из двух реализаций:
     * impls[0] — libimpl1.so - реализация №1
     * impls[1] — libimpl2.so - реализация №2
     */
    impl_t impls[2];
    const char *paths[2] = {"./libimpl1.so", "./libimpl2.so"};

    for (int i = 0; i < 2; ++i) {
        impls[i].handle = safe_dlopen(paths[i]);

        if (impls[i].handle == NULL) {
            impls[i].cos_fn = cos_stub;
            impls[i].pi_fn  = pi_stub;
            continue;
        }

        impls[i].cos_fn = safe_dlsym_cos(impls[i].handle);
        impls[i].pi_fn  = safe_dlsym_pi(impls[i].handle);
    }

    int current = 0;

    // Буфер для строки пользовательского ввода
    char line[256];

    // Главный цикл обработки команд до EOF
    while (fgets(line, sizeof(line), stdin) != NULL) {
        int cmd;
        if (sscanf(line, "%d", &cmd) != 1) {
            const char msg[] = "error: invalid command\n";
            write(STDERR_FILENO, msg, sizeof(msg) - 1);
            continue;
        }

        // переключение реализации
        if (cmd == 0) {
            current = 1 - current;
            char buf[128];
            int len = snprintf(buf, sizeof(buf),
                               "switched to implementation #%d\n",
                               current + 1);
            if (len > 0) {
                write(STDOUT_FILENO, buf, (size_t)len);
            }
            continue;
        }

        if (cmd == 1) {
            float a, dx;

            if (sscanf(line, "1 %f %f", &a, &dx) != 2) {
                const char msg[] = "error: command 1 expects: 1 <a> <dx>\n";
                write(STDERR_FILENO, msg, sizeof(msg) - 1);
                continue;
            }

            float res = impls[current].cos_fn(a, dx);

            char label[128];
            snprintf(label, sizeof(label), "cos_derivative(%.6f, %.6f)", a, dx);
            print_result(label, res);
            continue;
        }

        if (cmd == 2) {
            int k;

            if (sscanf(line, "2 %d", &k) != 1) {
                const char msg[] = "error: command 2 expects: 2 <k>\n";
                write(STDERR_FILENO, msg, sizeof(msg) - 1);
                continue;
            }

            float res = impls[current].pi_fn(k);

            char label[128];
            snprintf(label, sizeof(label), "pi(%d)", k);
            print_result(label, res);
            continue;
        }

        // Неизвестная команда
        const char msg[] = "error: unknown command (expected 0, 1 or 2)\n";
        write(STDERR_FILENO, msg, sizeof(msg) - 1);
    }

    for (int i = 0; i < 2; ++i) {
        if (impls[i].handle != NULL) {
            dlclose(impls[i].handle);
        }
    }

    return EXIT_SUCCESS;
}