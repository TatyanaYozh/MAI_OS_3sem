#include <stdio.h>      /* fgets(), sscanf(), snprintf() */
#include <stdlib.h>
#include <unistd.h>
#include "library.h"

static void print_result(const char *label, float value) {
    char buf[256];

    int len = snprintf(buf, sizeof(buf), "%s = %.10f\n", label, value);
    if (len > 0) {
        write(STDOUT_FILENO, buf, (size_t)len);
    }
}

int main(void) {
    // Буфер для одной строки пользовательского ввода
    char line[256];

    // Главный цикл: читаем строки до EOF
    while (fgets(line, sizeof(line), stdin) != NULL) {
        int cmd;
        if (sscanf(line, "%d", &cmd) != 1) {
            const char msg[] = "error: invalid command\n";
            write(STDERR_FILENO, msg, sizeof(msg) - 1);
            continue;
        }

        if (cmd == 0) {
            const char msg[] = "info: command 0 is only supported in program #2\n";
            write(STDERR_FILENO, msg, sizeof(msg) - 1);
            continue;
        }

        if (cmd == 1) {
            float a, dx;

            // Пытаемся разобрать два float после номера команды
            if (sscanf(line, "1 %f %f", &a, &dx) != 2) {
                const char msg[] = "error: command 1 expects: 1 <a> <dx>\n";
                write(STDERR_FILENO, msg, sizeof(msg) - 1);
                continue;
            }

            float res = cos_derivative(a, dx);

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

            float res = pi(k);

            char label[128];
            snprintf(label, sizeof(label), "pi(%d)", k);
            print_result(label, res);
            continue;
        }

        // Любая другая команда
        const char msg[] = "error: unknown command (expected 1 or 2)\n";
        write(STDERR_FILENO, msg, sizeof(msg) - 1);
    }

    // Нормальное завершение при EOF
    return EXIT_SUCCESS;
}