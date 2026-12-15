#ifndef COMMON_H
#define COMMON_H

#include <stdint.h>

#define BUF_SIZE 4096

// размещается в начале объекта разделяемой памяти
// процессы модифицируют поле buf по очереди
typedef struct {
    uint32_t len;           // фактическая длина данных в buf
    int done;               // флаг завершения, 0 - работаем, 1 - EOF
    char buf[BUF_SIZE];     // буфер для очередного чанка строки
} SharedData;

#endif /* COMMON_H */