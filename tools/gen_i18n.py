#!/usr/bin/env python3
# Regenera src/i18n.h y src/i18n.c desde tools/strings.py
#   python3 tools/gen_i18n.py
import os
here = os.path.dirname(os.path.abspath(__file__))
ns = {}
exec(open(os.path.join(here, "strings.py"), encoding="utf-8").read(), ns)
LANGS, S = ns["LANGS"], ns["S"]
keys = [r[0] for r in S]
assert len(keys) == len(set(keys)), "claves repetidas"
for r in S:
    assert len(r) == 1 + len(LANGS), r[0]

def esc(t):
    return t.replace("\\", "\\\\").replace('"', '\\"')

h = ["#ifndef I18N_H", "#define I18N_H", "", '#include "app_config.h"', "",
     "// Generado desde tools/strings.py: editar alli y regenerar (python3 tools/gen_i18n.py)", "typedef enum {"]
h += ["    %s%s," % (k, " = 0" if i == 0 else "") for i, k in enumerate(keys)]
h += ["    STR_COUNT", "} StrId;", "", "void i18n_set_lang(AppLang lang);", "AppLang i18n_get_lang(void);",
      "const char *i18n_get(StrId id);", "", "#endif // I18N_H", ""]
c = ['#include "i18n.h"', "", "// Generado desde tools/strings.py. Si falta un texto se usa el ingles.", "",
     "static AppLang g_current_lang = LANG_ESP;", "", "static const char * const g_strings[LANG_COUNT][STR_COUNT] = {"]
for li, L in enumerate(LANGS):
    c.append("    [LANG_%s] = {" % L)
    for r in S:
        if r[1 + li]:
            c.append('        [%s] = "%s",' % (r[0], esc(r[1 + li])))
    c.append("    },")
c += ["};", "", "void i18n_set_lang(AppLang lang) {", "    if (lang >= 0 && lang < LANG_COUNT) g_current_lang = lang;", "}", "",
      "AppLang i18n_get_lang(void) {", "    return g_current_lang;", "}", "",
      "const char *i18n_get(StrId id) {", '    if (id < 0 || id >= STR_COUNT) return "";',
      "    const char *s = g_strings[g_current_lang][id];", "    if (!s || !s[0]) s = g_strings[LANG_ENG][id];",
      '    return s ? s : "";', "}", ""]
src = os.path.join(here, "..", "src")
open(os.path.join(src, "i18n.h"), "w", encoding="utf-8").write("\n".join(h))
open(os.path.join(src, "i18n.c"), "w", encoding="utf-8").write("\n".join(c))
print("i18n regenerado: %d textos x %d idiomas" % (len(keys), len(LANGS)))
