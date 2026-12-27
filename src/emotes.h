#ifndef EMOTES_H
#define EMOTES_H

// Emotes de Kick para escribir en el chat: los del canal, los globales y los emoji.
//   GET kick.com/emotes/{slug} -> [ {canal, emotes[]}, {id:"Global"}, {id:"Emoji"} ]
//   En el mensaje van como "[emote:ID:NOMBRE]"; imagen: files.kick.com/emotes/ID/fullsize

#define EMO_GROUPS     3      // 0 = canal, 1 = global, 2 = emoji
#define EMO_GROUP_MAX  256

typedef struct {
    int  id;
    char name[40];
    unsigned char sub_only;   // solo suscriptores del canal
} KEmote;

void emotes_fetch(const char *slug);     // hilo; no hace nada si ya estan los de ese canal
int  emotes_busy(void);
const KEmote *emotes_group(int g, int *n);
// Cambia palabras sueltas que coinciden con un emote ("KEKW") por "[emote:ID:KEKW]"
void emotes_replace_names(const char *in, char *out, int cap);

#endif // EMOTES_H
