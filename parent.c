#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <semaphore.h>

#include "common.h"

static void die(const char *msg) {
    perror(msg);
    exit(EXIT_FAILURE);
}

// запуск дочерней программы с передачей ей имён SHM и двух семафоров
// через аргументы командной строки вместо pipe и dup2
static pid_t spawn(const char *path, const char *shm_name,
                   const char *sem_in_name, const char *sem_out_name) {
    pid_t pid = fork();
    if (pid < 0) {
        die("parent: fork");
    }

    if (pid == 0) {
        execl(path, path, shm_name, sem_in_name, sem_out_name, (char *)NULL);
        perror("parent: execl");
        _exit(EXIT_FAILURE);
    }
    return pid;
}

int main(void) {
    // Формируем уникальные имена для текущей группы процессов
    pid_t self_pid = getpid();
    char shm_name[64], sem_c1_name[64], sem_c2_name[64], sem_p_name[64];

    snprintf(shm_name,    sizeof(shm_name),    "/lab3_shm_%ld",    (long)self_pid);
    snprintf(sem_c1_name, sizeof(sem_c1_name), "/lab3_sem_c1_%ld", (long)self_pid);
    snprintf(sem_c2_name, sizeof(sem_c2_name), "/lab3_sem_c2_%ld", (long)self_pid);
    snprintf(sem_p_name,  sizeof(sem_p_name),  "/lab3_sem_p_%ld",  (long)self_pid);

    // Создаём именованный объект разделяемой памяти в RAM
    int shm_fd = shm_open(shm_name, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (shm_fd == -1) {
        die("parent: shm_open");
    }

    if (ftruncate(shm_fd, sizeof(SharedData)) == -1) {
        shm_unlink(shm_name);
        close(shm_fd);
        die("parent: ftruncate");
    }

    // Отображаем SHM в память. Нужны и чтение, и запись
    SharedData *shm = mmap(NULL, sizeof(SharedData), PROT_READ | PROT_WRITE,
                           MAP_SHARED, shm_fd, 0);
    if (shm == MAP_FAILED) {
        shm_unlink(shm_name);
        close(shm_fd);
        die("parent: mmap");
    }

    shm->len = 0;
    shm->done = 0;

    // Создаём 3 именованных семафора-события с начальным значением 0
    sem_unlink(sem_c1_name);
    sem_unlink(sem_c2_name);
    sem_unlink(sem_p_name);

    sem_t *sem_c1 = sem_open(sem_c1_name, O_CREAT | O_EXCL, 0600, 0);
    sem_t *sem_c2 = sem_open(sem_c2_name, O_CREAT | O_EXCL, 0600, 0);
    sem_t *sem_p  = sem_open(sem_p_name,  O_CREAT | O_EXCL, 0600, 0);
    if (sem_c1 == SEM_FAILED || sem_c2 == SEM_FAILED || sem_p == SEM_FAILED) {
        die("parent: sem_open");
    }

    // Запускаем child1 (ждёт sem_c1, будит sem_c2) и child2 (ждёт sem_c2, будит sem_p)
    pid_t c1 = spawn("./child1", shm_name, sem_c1_name, sem_c2_name);
    pid_t c2 = spawn("./child2", shm_name, sem_c2_name, sem_p_name);

    // Читаем строки произвольной длины и прогоняем их чанками по конвейеру
    printf("Enter lines (empty line or Ctrl+D to finish):\n");

    char *line = NULL;
    size_t cap = 0;
    ssize_t len;

    while ((len = getline(&line, &cap, stdin)) > 0) {
        // пустая строка завершает работу
        if (len == 1 && line[0] == '\n') {
            break;
        }

        printf("Result: ");

        size_t offset = 0;
        while (offset < (size_t)len) {
            size_t chunk = (size_t)len - offset;
            if (chunk > BUF_SIZE) {
                chunk = BUF_SIZE;
            }

            // Кладём чанк в разделяемую память
            memcpy(shm->buf, line + offset, chunk);
            shm->len = (uint32_t)chunk;
            shm->done = 0;

            // Будим child1 и ждём, пока цепочка child1 -> child2 завершит обработку
            if (sem_post(sem_c1) == -1) die("parent: sem_post(sem_c1)");
            if (sem_wait(sem_p) == -1)  die("parent: sem_wait(sem_p)");

            // Печатаем обработанный чанк
            fwrite(shm->buf, 1, shm->len, stdout);
            offset += chunk;
        }
        fflush(stdout);
    }
    free(line);

    // Сигнализируем дочерним процессам о завершении и ждём их выхода
    shm->done = 1;
    shm->len = 0;
    if (sem_post(sem_c1) == -1) die("parent: sem_post(sem_c1) on exit");
    if (sem_post(sem_c2) == -1) die("parent: sem_post(sem_c2) on exit");

    waitpid(c1, NULL, 0);
    waitpid(c2, NULL, 0);

    // Освобождаем и удаляем все системные ресурсы
    sem_close(sem_c1);
    sem_close(sem_c2);
    sem_close(sem_p);
    sem_unlink(sem_c1_name);
    sem_unlink(sem_c2_name);
    sem_unlink(sem_p_name);

    munmap(shm, sizeof(SharedData));
    close(shm_fd);
    shm_unlink(shm_name);

    return 0;
}