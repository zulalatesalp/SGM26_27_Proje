#define _POSIX_C_SOURCE 200809L

#include "deadlock.h"
#include <string.h>
#include <time.h>

/* Global izleyici referansi */
KilitlenmeIzleyici *g_izleyici = NULL;

/* Belirtilen sure kadar bekler; durdur bayragi gelirse erken cikar */
static void izleyici_bekle_ms(SistemDurumu *sistem, int sure_ms) {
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

/* Kilitlenme izleyici yapisini baslatir */
void kilitlenme_izleyici_baslat(KilitlenmeIzleyici *izleyici, SistemDurumu *sistem) {
    if (izleyici == NULL || sistem == NULL) {
        return;
    }

    memset(izleyici, 0, sizeof(KilitlenmeIzleyici));
    izleyici->sistem = sistem;
    pthread_mutex_init(&izleyici->kilit, NULL);

    for (int i = 0; i < MAX_IS_PARCACIGI; i++) {
        izleyici->durumlar[i].aktif = 0;
        izleyici->durumlar[i].beklenen_tampon = -1;
        izleyici->durumlar[i].bekleme_baslangic_ms = 0.0;
    }

    int sayi = sistem->is_parcacigi_sayisi;
    if (sayi > MAX_IS_PARCACIGI) {
        sayi = MAX_IS_PARCACIGI;
    }

    for (int i = 0; i < sayi; i++) {
        izleyici->durumlar[i].aktif = 1;
        strncpy(izleyici->durumlar[i].kimlik,
                sistem->is_parcaciklari[i].kimlik,
                MAX_AD_UZUNLUGU - 1);
        izleyici->durumlar[i].kimlik[MAX_AD_UZUNLUGU - 1] = '\0';
        izleyici->durumlar[i].beklenen_tampon = -1;
    }

    g_izleyici = izleyici;
}

/* Izleyici kaynaklarini serbest birakir */
void kilitlenme_izleyici_temizle(KilitlenmeIzleyici *izleyici) {
    if (izleyici == NULL) {
        return;
    }

    if (g_izleyici == izleyici) {
        g_izleyici = NULL;
    }

    pthread_mutex_destroy(&izleyici->kilit);
}

/* Bir is parcaciginin belirtilen tampon kilidini beklemeye basladigini kaydeder */
void kaynak_bekleme_bildir(KilitlenmeIzleyici *izleyici, int thread_idx, int tampon_idx) {
    if (izleyici == NULL || thread_idx < 0 || thread_idx >= MAX_IS_PARCACIGI ||
        tampon_idx < 0 || tampon_idx >= MAX_TAMPON) {
        return;
    }

    pthread_mutex_lock(&izleyici->kilit);
    izleyici->durumlar[thread_idx].beklenen_tampon = tampon_idx;
    izleyici->durumlar[thread_idx].bekleme_baslangic_ms = simdiki_zaman_ms();
    pthread_mutex_unlock(&izleyici->kilit);
}

/* Bir is parcaciginin belirtilen tampon kilidini aldigini kaydeder */
void kaynak_alindi_bildir(KilitlenmeIzleyici *izleyici, int thread_idx, int tampon_idx) {
    if (izleyici == NULL || thread_idx < 0 || thread_idx >= MAX_IS_PARCACIGI ||
        tampon_idx < 0 || tampon_idx >= MAX_TAMPON) {
        return;
    }

    pthread_mutex_lock(&izleyici->kilit);
    izleyici->durumlar[thread_idx].tutulan[tampon_idx] = 1;
    if (izleyici->durumlar[thread_idx].beklenen_tampon == tampon_idx) {
        izleyici->durumlar[thread_idx].beklenen_tampon = -1;
        izleyici->durumlar[thread_idx].bekleme_baslangic_ms = 0.0;
    }
    pthread_mutex_unlock(&izleyici->kilit);
}

/* Bir is parcaciginin belirtilen tampon kilidini biraktigini kaydeder */
void kaynak_birakildi_bildir(KilitlenmeIzleyici *izleyici, int thread_idx, int tampon_idx) {
    if (izleyici == NULL || thread_idx < 0 || thread_idx >= MAX_IS_PARCACIGI ||
        tampon_idx < 0 || tampon_idx >= MAX_TAMPON) {
        return;
    }

    pthread_mutex_lock(&izleyici->kilit);
    izleyici->durumlar[thread_idx].tutulan[tampon_idx] = 0;
    pthread_mutex_unlock(&izleyici->kilit);
}

/* Bekleme grafigi (Wait-For Graph) uzerinde DFS ile dongu arar */
static int dfs_dongu_bul(const KaynakDurumu *anlik,
                         int sayi,
                         int u,
                         int *ziyaret,
                         int *yigin,
                         int *yigin_boy,
                         int *dongu,
                         int *dongu_uzunluk) {
    ziyaret[u] = 1;
    yigin[(*yigin_boy)++] = u;

    int beklenen = anlik[u].beklenen_tampon;
    if (beklenen >= 0 && beklenen < MAX_TAMPON) {
        for (int v = 0; v < sayi; v++) {
            if (v == u || !anlik[v].aktif || !anlik[v].tutulan[beklenen]) {
                continue;
            }

            if (ziyaret[v] == 1) {
                /* Dongunun basladigi noktayi yigindan cikar */
                int bas = 0;
                while (bas < *yigin_boy && yigin[bas] != v) {
                    bas++;
                }
                int uzunluk = 0;
                for (int k = bas; k < *yigin_boy; k++) {
                    dongu[uzunluk++] = yigin[k];
                }
                *dongu_uzunluk = uzunluk;
                return 1;
            }

            if (ziyaret[v] == 0) {
                if (dfs_dongu_bul(anlik, sayi, v, ziyaret, yigin, yigin_boy,
                                  dongu, dongu_uzunluk)) {
                    return 1;
                }
            }
        }
    }

    (*yigin_boy)--;
    ziyaret[u] = 2;
    return 0;
}

/* Anlik kaynak durumlarinda kilitlenme dongusu olup olmadigini kontrol eder */
static int dongu_tespit_et(const KaynakDurumu *anlik,
                           int sayi,
                           int *dongu,
                           int *dongu_uzunluk) {
    int ziyaret[MAX_IS_PARCACIGI];
    int yigin[MAX_IS_PARCACIGI];
    memset(ziyaret, 0, sizeof(ziyaret));

    for (int i = 0; i < sayi; i++) {
        if (anlik[i].aktif && ziyaret[i] == 0) {
            int yigin_boy = 0;
            if (dfs_dongu_bul(anlik, sayi, i, ziyaret, yigin, &yigin_boy,
                              dongu, dongu_uzunluk)) {
                return 1;
            }
        }
    }

    return 0;
}

/* Belirli araliklarla kilitlenme kontrolu yapan arka plan is parcacigi */
void *kilitlenme_izle_thread(void *arg) {
    KilitlenmeIzleyici *izleyici = (KilitlenmeIzleyici *)arg;
    if (izleyici == NULL || izleyici->sistem == NULL) {
        return NULL;
    }

    SistemDurumu *sistem = izleyici->sistem;
    int onceki_kilitlenme_var = 0;

    sistem_log(sistem, "Kilitlenme izleyici baslatildi (kontrol araligi: 200 ms)");

    while (!sistem->durdur) {
        izleyici_bekle_ms(sistem, 200);
        if (sistem->durdur) {
            break;
        }

        KaynakDurumu anlik[MAX_IS_PARCACIGI];
        int sayi = sistem->is_parcacigi_sayisi;
        if (sayi > MAX_IS_PARCACIGI) {
            sayi = MAX_IS_PARCACIGI;
        }

        pthread_mutex_lock(&izleyici->kilit);
        memcpy(anlik, izleyici->durumlar, sizeof(anlik));
        pthread_mutex_unlock(&izleyici->kilit);

        int dongu[MAX_IS_PARCACIGI];
        int dongu_uzunluk = 0;

        if (dongu_tespit_et(anlik, sayi, dongu, &dongu_uzunluk)) {
            if (!onceki_kilitlenme_var) {
                char zincir[512];
                size_t poz = 0;
                zincir[0] = '\0';

                for (int i = 0; i < dongu_uzunluk; i++) {
                    int idx = dongu[i];
                    int r = anlik[idx].beklenen_tampon;
                    const char *tampon_adi = (r >= 0 && r < sistem->tampon_sayisi)
                                                 ? sistem->tamponlar[r].ad
                                                 : "?";
                    int yazilan = snprintf(zincir + poz, sizeof(zincir) - poz,
                                           "%s(%s bekler) -> ",
                                           anlik[idx].kimlik, tampon_adi);
                    if (yazilan > 0 && (size_t)yazilan < sizeof(zincir) - poz) {
                        poz += (size_t)yazilan;
                    }
                }

                if (dongu_uzunluk > 0) {
                    snprintf(zincir + poz, sizeof(zincir) - poz,
                             "%s", anlik[dongu[0]].kimlik);
                }

                pthread_mutex_lock(&sistem->metrikler.kilit);
                sistem->metrikler.kilitlenme_sayisi++;
                pthread_mutex_unlock(&sistem->metrikler.kilit);

                sistem_log(sistem, "[KILITLENME TESPIT EDILDI] Dongusel bekleme: %s", zincir);
                onceki_kilitlenme_var = 1;
            }
        } else {
            onceki_kilitlenme_var = 0;
        }
    }

    sistem_log(sistem, "Kilitlenme izleyici durdu");
    return NULL;
}