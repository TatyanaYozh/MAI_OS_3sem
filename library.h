#ifndef __LIBRARY_H
#define __LIBRARY_H

typedef float cos_derivative_func(float a, float dx);
typedef float pi_func(int k);

float cos_derivative(float a, float dx);
float pi(int k);

#endif /* __LIBRARY_H */