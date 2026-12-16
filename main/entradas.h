#ifndef entradas_h
#define entradas_h

#include "grusemb.h"

void vm_entradas_init(void); //pinos, ADC, filas, interrupcao dos botoes e tasks de entrada
bool vm_ler_evento(vm_evento_t *ev, int timeout_ms); //espera um evento (botoes primeiro). true = chegou

#endif
