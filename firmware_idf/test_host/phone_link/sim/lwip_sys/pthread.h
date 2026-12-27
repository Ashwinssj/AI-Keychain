// For lwIP's sys_arch.c only: "thread" storage per simulated task.
#pragma once
typedef unsigned pthread_key_t;
int pthread_key_create(pthread_key_t* key, void (*del)(void*));
void* pthread_getspecific(pthread_key_t key);
int pthread_setspecific(pthread_key_t key, const void* value);
