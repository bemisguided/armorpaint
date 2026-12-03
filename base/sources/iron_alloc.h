#pragma once

#include <stdlib.h>
#include <string.h>

// Fork only: upstream removed this macro (calloc and field assignment, ui_node_create), fork code that still uses it keeps compiling.
// point_t *p = ALLOC_INIT(point_t, {x: 1.5, y: 3.5});
#define ALLOC_INIT(type, ...) (type *)memcpy(malloc(sizeof(type)), (type[]){__VA_ARGS__}, sizeof(type))
