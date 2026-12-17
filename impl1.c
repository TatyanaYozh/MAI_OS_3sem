#include <math.h>
#include "library.h"

#ifdef _MSC_VER
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif

EXPORT float cos_derivative(float a, float dx) {
    // Защита от деления на ноль
    if (dx == 0.0f) {
        return NAN;
    }
    double a_d  = (double)a;
    double dx_d = (double)dx;
    double result = (cos(a_d + dx_d) - cos(a_d)) / dx_d;
    return (float)result;
}

EXPORT float pi(int k) {
    if (k <= 0) {
        return NAN;
    }

    // Накопитель суммы в double, чтобы не терять точность на больших k
    double sum = 0.0;

    // Цикл по слагаемым ряда
    for (int i = 0; i < k; ++i) {
        double term = 1.0 / (2.0 * (double)i + 1.0);
        // Знак чередуется
        if (i % 2 == 1) {
            term = -term;
        }

        sum += term;
    }
    return (float)(4.0 * sum);
}