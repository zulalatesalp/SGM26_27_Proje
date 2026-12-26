#define _POSIX_C_SOURCE 200809L

#include "utils.h"
#include "deadlock.h"
#include <errno.h>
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

/* pthread_mutex_timedlock icin gercek zamanli sinir uretir */
static struct timespec kilit_zaman_siniri(int ek_ms) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ek_ms / 1000;
    ts.tv_nsec += (long)(ek_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    return ts;
}

/* Ters kilit (Deney 3) modunda bu thread'in ikinci olarak alacagi tampon indeksini dondurur.
 * C1 (tampon 0'daki ilk tuketici): once A (0), sonra B (1) kilidini ister.
 * C5 (ara tuketici B->A): once B (1), sonra A (0) kilidini ister. */
static int ters_kilit_ikinci_tampon(SistemDurumu *sistem, IsParcacigiBilgi *bilgi) {
    if (!sistem->ters_kilit_modu || sistem->tampon_sayisi < 2) {
        return -1;
    }

    int kaynak_idx = tampon_indeks_bul(sistem, bilgi->kaynak_tampon);
    if (kaynak_idx < 0) {
        return -1;
    }

    if (bilgi->tur == TUR_ARA_TUKETICI) {
        int hedef_idx = tampon_indeks_bul(sistem, bilgi->hedef_tampon);
        if (hedef_idx >= 0 && hedef_idx != kaynak_idx) {
            return hedef_idx;
        }
    }

    if (bilgi->tur == TUR_TUKETICI && kaynak_idx == 0) {
        for (int i = 0; i < sistem->is_parcacigi_sayisi; i++) {
            if (sistem->is_parcaciklari[i].tur == TUR_TUKETICI &&
                tampon_indeks_bul(sistem, sistem->is_parcaciklari[i].kaynak_tampon) == 0) {
                return (i == bilgi->indeks) ? 1 : -1;
            }
        }
    }

    if (bilgi->tur == TUR_TUKETICI && kaynak_idx == 1) {
        int ara_var = 0;
        for (int i = 0; i < sistem->is_parcacigi_sayisi; i++) {
            if (sistem->is_parcaciklari[i].tur == TUR_ARA_TUKETICI) {
                ara_var = 1;
                break;
            }
        }
        if (!ara_var) {
            for (int i = 0; i < sistem->is_parcacigi_sayisi; i++) {
                if (sistem->is_parcaciklari[i].tur == TUR_TUKETICI &&
                    tampon_indeks_bul(sistem, sistem->is_parcaciklari[i].kaynak_tampon) == 1) {
                    return (i == bilgi->indeks) ? 0 : -1;
                }
            }
        }
    }

    return -1;
}

/* Deney 3 icin iki tampon kilidini zit sirada alarak dongusel bekleme olusturur */
static void ters_kilit_senaryosu(SistemDurumu *sistem,
                                 IsParcacigiBilgi *bilgi,
                                 int ilk_idx,
                                 int ikinci_idx) {
    SinirliTampon *ilk = &sistem->tamponlar[ilk_idx];
    SinirliTampon *ikinci = &sistem->tamponlar[ikinci_idx];

    if (g_izleyici != NULL) {
        kaynak_bekleme_bildir(g_izleyici, bilgi->indeks, ilk_idx);
    }
    pthread_mutex_lock(&ilk->kilit);
    if (g_izleyici != NULL) {
        kaynak_alindi_bildir(g_izleyici, bilgi->indeks, ilk_idx);
    }

    sistem_log(sistem, "[TERS KILIT] %s, %s tampon kilidini aldi",
               bilgi->kimlik, ilk->ad);

    /* Diger is parcaciginin karsi tampon kilidini almasi icin kisa bekleme */
    tuketici_bekle_ms(sistem, 300);

    if (sistem->durdur) {
        if (g_izleyici != NULL) {
            kaynak_birakildi_bildir(g_izleyici, bilgi->indeks, ilk_idx);
        }
        pthread_mutex_unlock(&ilk->kilit);
        return;
    }

    sistem_log(sistem, "[TERS KILIT] %s, %s kilidini tutarken %s tampon kilidini bekliyor",
               bilgi->kimlik, ilk->ad, ikinci->ad);

    if (g_izleyici != NULL) {
        kaynak_bekleme_bildir(g_izleyici, bilgi->indeks, ikinci_idx);
    }

    double bekle_bas = simdiki_zaman_ms();
    int ikinci_alindi = 0;

    while (!sistem->durdur) {
        struct timespec sinir = kilit_zaman_siniri(100);
        int rc = pthread_mutex_timedlock(&ikinci->kilit, &sinir);
        if (rc == 0) {
            ikinci_alindi = 1;
            break;
        }
        if (rc != ETIMEDOUT) {
            break;
        }
    }

    double bekle_sure = simdiki_zaman_ms() - bekle_bas;
    pthread_mutex_lock(&sistem->metrikler.kilit);
    sistem->metrikler.toplam_bekleme_ms += bekle_sure;
    sistem->metrikler.bekleme_sayisi++;
    pthread_mutex_unlock(&sistem->metrikler.kilit);

    if (ikinci_alindi) {
        if (g_izleyici != NULL) {
            kaynak_alindi_bildir(g_izleyici, bilgi->indeks, ikinci_idx);
            kaynak_birakildi_bildir(g_izleyici, bilgi->indeks, ikinci_idx);
        }
        pthread_mutex_unlock(&ikinci->kilit);
    }

    if (g_izleyici != NULL) {
        kaynak_birakildi_bildir(g_izleyici, bilgi->indeks, ilk_idx);
    }
    sistem_log(sistem, "[TERS KILIT] %s, %s tampon kilidini birakti",
               bilgi->kimlik, ilk->ad);
    pthread_mutex_unlock(&ilk->kilit);

    /* Karsi thread henuz hazir degildiyse kisa nefes payi birak */
    if (ikinci_alindi && !sistem->durdur) {
        tuketici_bekle_ms(sistem, 150);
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

    int kaynak_idx = tampon_indeks_bul(sistem, bilgi->kaynak_tampon);
    SinirliTampon *kaynak = tampon_bul(sistem, bilgi->kaynak_tampon);
    if (kaynak == NULL || kaynak_idx < 0) {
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

    int ters_ikinci_idx = ters_kilit_ikinci_tampon(sistem, bilgi);
    int tuketilen_sayac = 0;
    int aktarilan_sayac = 0;

    while (!sistem->durdur) {
        /* Deney 3 ters kilit modu: 500 ms normal akistan sonra zit kilit senaryosuna gec */
        if (ters_ikinci_idx >= 0 &&
            (simdiki_zaman_ms() - sistem->baslangic_ms) >= 500.0) {
            ters_kilit_senaryosu(sistem, bilgi, kaynak_idx, ters_ikinci_idx);
            if (sistem->durdur) {
                break;
            }
            continue;
        }

        int veri = 0;

        if (tampon_cikar(sistem, kaynak, &veri, bilgi->kimlik, bilgi->indeks) != 0) {
            break;
        }

        tuketilen_sayac++;
        pthread_mutex_lock(&sistem->metrikler.kilit);
        sistem->metrikler.toplam_tuketilen++;
        pthread_mutex_unlock(&sistem->metrikler.kilit);

        if (ara_tuketici_mi) {
            /* Ters kilit zamani geldiyse dolu A tamponunda takilmadan senaryoya gec */
            if (ters_ikinci_idx >= 0 &&
                (simdiki_zaman_ms() - sistem->baslangic_ms) >= 500.0) {
                continue;
            }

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
