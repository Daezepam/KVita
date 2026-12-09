#ifndef PREDICTIONS_H
#define PREDICTIONS_H

// Predicciones (apuestas con puntos del canal) usando la sesion vinculada.
//   Leer:    GET  kick.com/api/v2/channels/{slug}/predictions/latest
//   Apostar: POST kick.com/api/v2/channels/{slug}/predictions/vote  {"amount":N,"outcome_id":"..."}
// Mientras se ve un directo, un hilo consulta "latest" cada pocos segundos.

#define PRED_MAX_OUTCOMES 10

typedef enum {
    PRED_NONE = 0,     // no hay predicción (o nunca hubo)
    PRED_ACTIVE,       // abierta: se puede apostar
    PRED_LOCKED,       // cerrada a apuestas, esperando resultado
    PRED_RESOLVED,     // con ganador
    PRED_CANCELLED,
    PRED_OTHER
} PredState;

typedef struct {
    char id[48];
    char title[72];
    long long total;       // puntos apostados
    int  votes;
    double rate;           // return_rate
    int  winner;
} PredOutcome;

typedef struct {
    int  valid;
    char id[48];
    char title[128];
    char state_raw[24];
    PredState state;
    PredOutcome out[PRED_MAX_OUTCOMES];
    int  n_out;
    int  duration;              // segundos
    long long created_epoch;    // segundos UTC
    long long locked_epoch;     // 0 si no viene
    // tu apuesta (si ya apostaste)
    int  voted;
    char vote_outcome[48];
    long long vote_amount;
    // tu saldo de puntos en el canal (-1 si no se conoce)
    long long balance;
} Prediction;

void pred_start(const char *slug);     // no bloquea; solo con cuenta vinculada
void pred_stop(void);
void pred_poke(void);                  // pedir una actualización ya (al abrir el panel)
int  pred_get(Prediction *out);        // copia; devuelve out->valid

void pred_vote(int outcome_index, long long amount);   // hilo
int  pred_vote_busy(void);
// una vez: 0 nada, 1 apuesta aceptada, <0 error (-código http/curl). msg = mensaje de Kick (puede ir vacío)
int  pred_vote_poll(char *msg, int cap);

long long pred_now_epoch(void);        // hora UTC de la consola en segundos

#endif // PREDICTIONS_H
