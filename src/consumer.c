#define _POSIX_C_SOURCE 200809L

#include "utils.h"
#include <time.h>

/* Belirtilen sure kadar bekler; durdur bayragi gelirse erken cikar */
static void tuketici_bekle_ms(SistemDurumu *sistem, int sure_ms) {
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

/* Normal tuketici ve ara tuketici is parcaciklarinin ana calisma fonksiyonu */
void *tuketici_calis(void *arg) {
    IsParcacigiArg *is_arg = (IsParcacigiArg *)arg;
    if (is_arg == NULL || is_arg->sistem == NULL || is_arg->bilgi == NULL) {
        return NULL;
    }

    SistemDurumu *sistem = is_arg->sistem;
    IsParcacigiBilgi *bilgi = is_arg->bilgi;
    int ara_tuketici_mi = (bilgi->tur == TUR_ARA_TUKETICI);

    SinirliTampon *kaynak = tampon_bul(sistem, bilgi->kaynak_tampon);
    if (kaynak == NULL) {
        sistem_log(sistem, "Hata: Tuketici %s icin kaynak tampon (%s) bulunamadi",
                   bilgi->kimlik, bilgi->kaynak_tampon);
        return NULL;
    }

    SinirliTampon *hedef = NULL;
    if (ara_tuketici_mi) {
        hedef = tampon_bul(sistem, bilgi->hedef_tampon);
        if (hedef == NULL) {
            sistem_log(sistem, "Hata: Ara tuketici %s icin hedef tampon (%s) bulunamadi",
                       bilgi->kimlik, bilgi->hedef_tampon);
            return NULL;
        }
        sistem_log(sistem, "Ara tuketici %s basladi (kaynak: %s, hedef: %s, aralik: %d ms)",
                   bilgi->kimlik, bilgi->kaynak_tampon, bilgi->hedef_tampon, bilgi->aralik_ms);
    } else {
        sistem_log(sistem, "Tuketici %s basladi (kaynak: %s, aralik: %d ms)",
                   bilgi->kimlik, bilgi->kaynak_tampon, bilgi->aralik_ms);
    }

    int tuketilen_sayac = 0;
    int aktarilan_sayac = 0;

    while (!sistem->durdur) {
        int veri = 0;

        if (tampon_cikar(sistem, kaynak, &veri, bilgi->kimlik, bilgi->indeks) != 0) {
            break;
        }

        tuketilen_sayac++;
        pthread_mutex_lock(&sistem->metrikler.kilit);
        sistem->metrikler.toplam_tuketilen++;
        pthread_mutex_unlock(&sistem->metrikler.kilit);

        if (ara_tuketici_mi) {
            if (tampon_ekle(sistem, hedef, veri, bilgi->kimlik, bilgi->indeks) != 0) {
                break;
            }

            aktarilan_sayac++;
            pthread_mutex_lock(&sistem->metrikler.kilit);
            sistem->metrikler.toplam_uretilen++;
            pthread_mutex_unlock(&sistem->metrikler.kilit);
        }

        if (bilgi->aralik_ms > 0) {
            tuketici_bekle_ms(sistem, bilgi->aralik_ms);
        }
    }

    if (ara_tuketici_mi) {
        sistem_log(sistem, "Ara tuketici %s durdu (tuketilen: %d, aktarilan: %d)",
                   bilgi->kimlik, tuketilen_sayac, aktarilan_sayac);
    } else {
        sistem_log(sistem, "Tuketici %s durdu (toplam tuketim: %d)",
                   bilgi->kimlik, tuketilen_sayac);
    }

    return NULL;
}