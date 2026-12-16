#ifndef saidas_h
#define saidas_h

#include "grusemb.h"

void vm_saidas_init(void);         //configura LEDs e buzzer (LEDs comecam apagados)
void vm_leds(vm_estado_t estado);  //acende os LEDs conforme o estado
void vm_som(vm_som_t som);         //toca um som no buzzer

#endif
