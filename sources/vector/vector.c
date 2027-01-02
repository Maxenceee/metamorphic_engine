#include <stdlib.h>
#include <string.h>
#include "vector.h"

Vector*
vector_new(size_t type, size_t initial_capacity)
{
	Vector *vec = malloc(sizeof(Vector));
	if (!vec)
	{
		return NULL;
	}
	vec->data = malloc(type * initial_capacity);
	if (!vec->data)
	{
		free(vec);
		return NULL;
	}
	vec->size = 0;
	vec->type_size = type;
	vec->capacity = initial_capacity;
	return vec;
}

size_t
vector_push_back(Vector *vec, void *item)
{
	if (vec->size >= vec->capacity)
	{
		if (vec->capacity == 0)
		{
			vec->capacity = 16;
		}
		else
		{
			vec->capacity *= 2;
		}
		vec->data = realloc(vec->data, vec->type_size * vec->capacity);
		if (!vec->data)
		{
			return 0;
		}
	}
	vec->data[vec->size++] = item;
	return vec->size;
}

void*
vector_find(Vector *vec, int (*cmp)(void *, void *), void *key)
{
	for (size_t i = 0; i < vec->size; i++)
	{
		if (cmp(vec->data[i], key) == 0)
		{
			return vec->data[i];
		}
	}
	return NULL;
}

void
vector_delete(Vector *vec)
{
	if (vec->data)
	{
		free(vec->data);
	}
	free(vec);
}

void*
vector_get(Vector *vec, size_t index)
{
	if (index >= vec->size)
	{
		return NULL;
	}
	return vec->data[index];
}

size_t
vector_size(Vector *vec)
{
	return vec->size;
}
