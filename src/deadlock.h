#ifndef DEADLOCK_H
#define DEADLOCK_H

#include "utils.h"

/* Her is parcaciginin anlik kaynak tutma ve bekleme durumu */
typedef struct {
    int aktif;
    char kimlik[MAX_AD_UZUNLUGU];
    int tutulan[MAX_TAMPON];
    int beklenen_tampon;
    double bekleme_baslangic_ms;
} KaynakDurumu;

/* Kilitlenme tespit modulu durum yapisi */
typedef struct {
    SistemDurumu *sistem;
    KaynakDurumu durumlar[MAX_IS_PARCACIGI];
    pthread_mutex_t kilit;
} KilitlenmeIzleyici;

void kilitlenme_izleyici_baslat(KilitlenmeIzleyici *izleyici, SistemDurumu *sistem);
void kilitlenme_izleyici_temizle(KilitlenmeIzleyici *izleyici);
void kaynak_bekleme_bildir(KilitlenmeIzleyici *izleyici, int thread_idx, int tampon_idx);
void kaynak_alindi_bildir(KilitlenmeIzleyici *izleyici, int thread_idx, int tampon_idx);
void kaynak_birakildi_bildir(KilitlenmeIzleyici *izleyici, int thread_idx, int tampon_idx);
void *kilitlenme_izle_thread(void *arg);

/* Global izleyici referansi */
extern KilitlenmeIzleyici *g_izleyici;

#endif