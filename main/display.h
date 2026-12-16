#ifndef display_h
#define display_h

#include "grusemb.h"

void vm_display_init(void);                            //liga o I2C e o OLED (se nao achar, segue so com o serial)
void vm_msg(const char *fmt, ...);                     //mensagem no serial e, por 2,5s, no OLED (igual printf)
void vm_tela(int sel, int credito, vm_estado_t estado); //redesenha a tela inteira
void vm_liberar_produto(int sel, int credito);         //barra "LIBERANDO" (3 s)

#endif
