#ifndef clima_h
#define clima_h

#include <stdbool.h>

extern int  temperatura, umidade; //última leitura do DHT11 (-1 = falha)
extern bool refrigerando;         //relé da refrigeração ligado?

void vm_clima_init(void); //configura o pino do DHT11 e do rele
void vm_clima(void);      //le o DHT11 e liga/desliga o rele (com histerese)

#endif
