#ifndef VECTOR_H
#define VECTOR_H

#include <stddef.h>

typedef struct {
	void **data;
	size_t type_size;
	size_t size;
	size_t capacity;
} Vector;

Vector*	vector_new(size_t type, size_t initial_capacity);
size_t	vector_push_back(Vector *vec, void *item);
void*	vector_find(Vector *vec, int (*cmp)(void *, void *), void *key);
void	vector_delete(Vector *vec);

void*	vector_get(Vector *vec, size_t index);
size_t	vector_size(Vector *vec);

#endif /* VECTOR_H */