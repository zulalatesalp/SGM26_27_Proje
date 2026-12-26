#define _POSIX_C_SOURCE 200809L

#include "utils.h"
#include <time.h>

/* Belirtilen sure kadar bekler; durdur bayragi gelirse erken cikar */
static void uretici_bekle_ms(SistemDurumu *sistem, int sure_ms) {
    int kalan = sure_ms;
    while (kalan > 0 && !sistem->durdur) {
        int adim = (kalan > 50) ? 50 : kalan;
        struct timespec ts;
        ts.tv_sec = adim / 1000;
        ts.tv_nsec = (long)(adim % 1000) * 1000000L;
        nanosleep(&ts, NULL);
        kalan -= adim;
    }
}

/* Uretici (producer) is parcaciginin ana calisma fonksiyonu */
void *uretici_calis(void *arg) {
    IsParcacigiArg *is_arg = (IsParcacigiArg *)arg;
    if (is_arg == NULL || is_arg->sistem == NULL || is_arg->bilgi == NULL) {
        return NULL;
    }

    SistemDurumu *sistem = is_arg->sistem;
    IsParcacigiBilgi *bilgi = is_arg->bilgi;

    SinirliTampon *hedef = tampon_bul(sistem, bilgi->hedef_tampon);
    if (hedef == NULL) {
        sistem_log(sistem, "Hata: Uretici %s icin hedef tampon (%s) bulunamadi",
                   bilgi->kimlik, bilgi->hedef_tampon);
        return NULL;
    }

    sistem_log(sistem, "Uretici %s basladi (hedef: %s, aralik: %d ms)",
               bilgi->kimlik, bilgi->hedef_tampon, bilgi->aralik_ms);

    int sayac = 0;
    while (!sistem->durdur) {
        int veri = (bilgi->indeks + 1) * 1000 + (++sayac);

        if (tampon_ekle(sistem, hedef, veri, bilgi->kimlik, bilgi->indeks) != 0) {
            sayac--;
            break;
        }

        pthread_mutex_lock(&sistem->metrikler.kilit);
        sistem->metrikler.toplam_uretilen++;
        pthread_mutex_unlock(&sistem->metrikler.kilit);

        if (bilgi->aralik_ms > 0) {
            uretici_bekle_ms(sistem, bilgi->aralik_ms);
        }
    }

    sistem_log(sistem, "Uretici %s durdu (toplam uretim: %d)",
               bilgi->kimlik, sayac);
    return NULL;
}