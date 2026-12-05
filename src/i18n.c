#include "i18n.h"
#ifndef NO_I18N

#define DOMAIN "pacland"

void i18n_init(void) {
    /* To try the catalogs of a build before installing them: make LOCALEDIR=$PWD/build/locale */
    bindtextdomain(DOMAIN, LOCALEDIR);
    bind_textdomain_codeset(DOMAIN, "UTF-8");
    textdomain(DOMAIN);
}

#endif /* NO_I18N */
