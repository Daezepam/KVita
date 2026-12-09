#ifndef SLEEP_TIMER_H
#define SLEEP_TIMER_H

// Temporizador de apagado del reproductor (START): OFF -> 15 -> 30 -> 60 -> 90 -> OFF minutos.
// Al terminar se detiene la reproduccion y la consola puede suspenderse sola.

int  sleep_timer_cycle(void);        // pasa a la siguiente opcion; devuelve los minutos (0 = apagado)
void sleep_timer_off(void);
int  sleep_timer_remaining(void);    // segundos que quedan (0 = apagado)
int  sleep_timer_expired(void);      // 1 una sola vez cuando llega a cero

#endif // SLEEP_TIMER_H
