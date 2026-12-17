#include <math.h>
#include "library.h"

#ifdef _MSC_VER
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif

EXPORT float cos_derivative(float a, float dx) {
    if (dx == 0.0f) {
        return NAN;
    }
    double a_d  = (double)a;
    double dx_d = (double)dx;
    //Центральная разность
    double result = (cos(a_d + dx_d) - cos(a_d - dx_d)) / (2.0 * dx_d);
    return (float)result;
}

EXPORT float pi(int k) {
    if (k <= 0) {
        return NAN;
    }
    // Накопитель произведения
    double product = 1.0;

    // Цикл по множителям: i = 1 .. k
    for (int i = 1; i <= k; ++i) {
        double i_d = (double)i;

        // Числитель
        double numerator = 4.0 * i_d * i_d;

        // Знаменатель
        double denominator = numerator - 1.0;

        product *= numerator / denominator;
    }
    return (float)(2.0 * product);
}