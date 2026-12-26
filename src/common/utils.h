#ifndef UTILS_H
#define UTILS_H

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#define MAX_TAMPON 10
#define MAX_IS_PARCACIGI 64
#define MAX_AD_UZUNLUGU 16

/* Is parcaciginin gorev turu */
typedef enum {
    TUR_URETICI = 0,
    TUR_TUKETICI = 1,
    TUR_ARA_TUKETICI = 2
} IsParcacigiTuru;

/* Sinirli tampon yapisi */
typedef struct {
    char ad[MAX_AD_UZUNLUGU];
    int kapasite;
    int *veriler;
    int bas;
    int son;
    int adet;
    pthread_mutex_t kilit;
    pthread_cond_t dolu_degil;
    pthread_cond_t bos_degil;
} SinirliTampon;

/* Yapilandirma dosyasindan okunan is parcacigi bilgisi */
typedef struct {
    int indeks;
    char kimlik[MAX_AD_UZUNLUGU];
    IsParcacigiTuru tur;
    char kaynak_tampon[MAX_AD_UZUNLUGU];
    char hedef_tampon[MAX_AD_UZUNLUGU];
    int aralik_ms;
} IsParcacigiBilgi;

/* Performans olcum metrikleri */
typedef struct {
    long toplam_uretilen;
    long toplam_tuketilen;
    double toplam_bekleme_ms;
    long bekleme_sayisi;
    double toplam_bloke_ms;
    long bloke_sayisi;
    int kilitlenme_sayisi;
    pthread_mutex_t kilit;
} SistemMetrikleri;

/* Tum programin ortak durumu */
typedef struct {
    int calisma_suresi_sn;
    int tampon_sayisi;
    SinirliTampon tamponlar[MAX_TAMPON];
    int is_parcacigi_sayisi;
    IsParcacigiBilgi is_parcaciklari[MAX_IS_PARCACIGI];
    int ters_kilit_modu;
    volatile int durdur;
    double baslangic_ms;
    SistemMetrikleri metrikler;
    pthread_mutex_t log_kilidi;
} SistemDurumu;

/* Thread fonksiyonlarina gonderilen arguman */
typedef struct {
    SistemDurumu *sistem;
    IsParcacigiBilgi *bilgi;
} IsParcacigiArg;

/* Zaman ve log yardimcilari */
double simdiki_zaman_ms(void);
void sistem_log(SistemDurumu *sistem, const char *bicim, ...);

/* Yapilandirma ve tampon fonksiyonlari */
int yapilandirma_oku(const char *dosya_yolu, SistemDurumu *sistem);
SinirliTampon *tampon_bul(SistemDurumu *sistem, const char *ad);
int tampon_indeks_bul(SistemDurumu *sistem, const char *ad);
void tampon_baslat(SinirliTampon *tampon, const char *ad, int kapasite);
void tampon_temizle(SinirliTampon *tampon);
int tampon_ekle(SistemDurumu *sistem, SinirliTampon *tampon, int veri, const char *kimlik, int thread_idx);
int tampon_cikar(SistemDurumu *sistem, SinirliTampon *tampon, int *veri, const char *kimlik, int thread_idx);

/* Metrik fonksiyonlari */
void metrik_baslat(SistemMetrikleri *metrikler);
void metrik_yazdir(SistemDurumu *sistem);

/* Producer ve Consumer thread giris fonksiyonlari */
void *uretici_calis(void *arg);
void *tuketici_calis(void *arg);

#endif