#define _POSIX_C_SOURCE 200809L

#include "utils.h"
#include "deadlock.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>

// Sistem saatinden milisaniye cinsinden anlik zaman degeri dondurur.
// Log zaman damgalari ve bekleme suresi olcumleri icin kullanilir.
double simdiki_zaman_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1000000.0;
}

// Birden fazla thread ayni anda ekrana yazarken satirlar karismasin diye
// log_kilidi ile korunan zaman damgali log yazdirma fonksiyonu.
void sistem_log(SistemDurumu *sistem, const char *bicim, ...)
{
    va_list args;
    double gecen = simdiki_zaman_ms() - sistem->baslangic_ms;

    pthread_mutex_lock(&sistem->log_kilidi);
    printf("[%8.2f ms] ", gecen);
    va_start(args, bicim);
    vprintf(bicim, args);
    va_end(args);
    printf("\n");
    fflush(stdout);
    pthread_mutex_unlock(&sistem->log_kilidi);
}

// Verilen tampon adinin sistem->tamponlar dizisindeki indeksini bulur.
// Bulunamazsa -1 dondurur.
int tampon_indeks_bul(SistemDurumu *sistem, const char *ad)
{
    for (int i = 0; i < sistem->tampon_sayisi; i++)
    {
        if (strcmp(sistem->tamponlar[i].ad, ad) == 0)
        {
            return i;
        }
    }
    return -1;
}

// Tampon adina gore ilgili SinirliTampon yapisinin adresini dondurur.
SinirliTampon *tampon_bul(SistemDurumu *sistem, const char *ad)
{
    int idx = tampon_indeks_bul(sistem, ad);
    if (idx < 0)
    {
        return NULL;
    }
    return &sistem->tamponlar[idx];
}

// Config dosyasindan okunan satirdaki "//" yorum kismini keser
// ve bastaki/sondaki bosluk ile satir sonu karakterlerini temizler.
static void satiri_temizle(char *satir)
{
    char *yorum = strstr(satir, "//");
    if (yorum != NULL)
    {
        *yorum = '\0';
    }

    int len = (int)strlen(satir);
    while (len > 0 && isspace((unsigned char)satir[len - 1]))
    {
        satir[--len] = '\0';
    }

    char *bas = satir;
    while (*bas && isspace((unsigned char)*bas))
    {
        bas++;
    }
    if (bas != satir)
    {
        memmove(satir, bas, strlen(bas) + 1);
    }
}

// Kimlik adina (ornegin "P1", "C3") gore is parcacigi indeksini bulur.
static int thread_bul(SistemDurumu *sistem, const char *kimlik)
{
    for (int i = 0; i < sistem->is_parcacigi_sayisi; i++)
    {
        if (strcmp(sistem->is_parcaciklari[i].kimlik, kimlik) == 0)
        {
            return i;
        }
    }
    return -1;
}

// Verilen yapilandirma dosyasini satir satir okuyarak tampon boyutlarini,
// calisma suresini, thread baglantilarini ve ms araliklarini doldurur.
int yapilandirma_oku(const char *dosya_yolu, SistemDurumu *sistem)
{
    FILE *fp = fopen(dosya_yolu, "r");
    if (fp == NULL)
    {
        perror("Yapilandirma dosyasi acilamadi");
        return -1;
    }

    memset(sistem, 0, sizeof(SistemDurumu));
    sistem->calisma_suresi_sn = 20;
    pthread_mutex_init(&sistem->log_kilidi, NULL);

    char satir[256];
    while (fgets(satir, sizeof(satir), fp) != NULL)
    {
        satiri_temizle(satir);
        if (satir[0] == '\0')
        {
            continue;
        }

        // Deney 3 icin ters kilit alma (kasitli deadlock) modunu acar
        if (strcmp(satir, "DEADLOCK_TEST") == 0)
        {
            sistem->ters_kilit_modu = 1;
            continue;
        }

        // Toplam calisma suresi satiri (ornek: t:60)
        if ((satir[0] == 't' || satir[0] == 'T') && satir[1] == ':')
        {
            sistem->calisma_suresi_sn = atoi(satir + 2);
            continue;
        }

        // Tampon tanimi satiri (ornek: A[22], B[12])
        char *ac = strchr(satir, '[');
        char *kapa = strchr(satir, ']');
        if (ac != NULL && kapa != NULL && kapa > ac)
        {
            if (sistem->tampon_sayisi >= MAX_TAMPON)
            {
                continue;
            }
            *ac = '\0';
            *kapa = '\0';
            int kap = atoi(ac + 1);
            if (kap > 0)
            {
                tampon_baslat(&sistem->tamponlar[sistem->tampon_sayisi], satir, kap);
                sistem->tampon_sayisi++;
            }
            continue;
        }

        // Thread baglanti satirlari (P1>A, A>C1 veya B>C3>A)
        char *ilk_ok = strchr(satir, '>');
        if (ilk_ok != NULL)
        {
            if (sistem->is_parcacigi_sayisi >= MAX_IS_PARCACIGI)
            {
                continue;
            }
            char *ikinci_ok = strchr(ilk_ok + 1, '>');
            IsParcacigiBilgi *t = &sistem->is_parcaciklari[sistem->is_parcacigi_sayisi];
            memset(t, 0, sizeof(IsParcacigiBilgi));
            t->indeks = sistem->is_parcacigi_sayisi;
            t->aralik_ms = 10;

            if (ikinci_ok != NULL)
            {
                // Iki ok varsa hem tuketip hem ureten ara tuketicidir (B>C3>A)
                *ilk_ok = '\0';
                *ikinci_ok = '\0';
                t->tur = TUR_ARA_TUKETICI;
                snprintf(t->kaynak_tampon, MAX_AD_UZUNLUGU, "%s", satir);
                snprintf(t->kimlik, MAX_AD_UZUNLUGU, "%s", ilk_ok + 1);
                snprintf(t->hedef_tampon, MAX_AD_UZUNLUGU, "%s", ikinci_ok + 1);
            }
            else
            {
                *ilk_ok = '\0';
                char *sol = satir;
                char *sag = ilk_ok + 1;
                if (tampon_indeks_bul(sistem, sol) >= 0)
                {
                    // Sol taraf tampon adiysa bu bir tuketicidir (A>C1)
                    t->tur = TUR_TUKETICI;
                    snprintf(t->kaynak_tampon, MAX_AD_UZUNLUGU, "%s", sol);
                    snprintf(t->kimlik, MAX_AD_UZUNLUGU, "%s", sag);
                }
                else
                {
                    // Sol taraf thread kimligiyse bu bir ureticidir (P1>A)
                    t->tur = TUR_URETICI;
                    snprintf(t->kimlik, MAX_AD_UZUNLUGU, "%s", sol);
                    snprintf(t->hedef_tampon, MAX_AD_UZUNLUGU, "%s", sag);
                }
            }
            sistem->is_parcacigi_sayisi++;
            continue;
        }

        // Thread zamanlama satiri (ornek: P1:10 veya C1:10)
        char *iki_nokta = strchr(satir, ':');
        if (iki_nokta != NULL)
        {
            *iki_nokta = '\0';
            int idx = thread_bul(sistem, satir);
            if (idx >= 0)
            {
                sistem->is_parcaciklari[idx].aralik_ms = atoi(iki_nokta + 1);
            }
        }
    }

    fclose(fp);

    // Proje gereksinimi: en az 1 tampon ve en az 3 is parcacigi tanimli olmali
    if (sistem->tampon_sayisi == 0 || sistem->is_parcacigi_sayisi < 3)
    {
        fprintf(stderr, "Hata: En az 1 tampon ve 3 is parcacigi olmali.\n");
        return -1;
    }

    return 0;
}

// Sinirli tampon (bounded buffer) icin bellek ayirir, mutex ve kosul
// degiskenlerini (condition variable) baslatir.
void tampon_baslat(SinirliTampon *tampon, const char *ad, int kapasite)
{
    memset(tampon, 0, sizeof(SinirliTampon));
    snprintf(tampon->ad, MAX_AD_UZUNLUGU, "%s", ad);
    tampon->kapasite = kapasite;
    tampon->veriler = (int *)calloc((size_t)kapasite, sizeof(int));
    tampon->bas = 0;
    tampon->son = 0;
    tampon->adet = 0;
    pthread_mutex_init(&tampon->kilit, NULL);
    pthread_cond_init(&tampon->dolu_degil, NULL);
    pthread_cond_init(&tampon->bos_degil, NULL);
}

// Uygulama kapanirken tamponun ayirdigi bellegi ve senkronizasyon araclarini serbest birakir.
void tampon_temizle(SinirliTampon *tampon)
{
    if (tampon->veriler != NULL)
    {
        free(tampon->veriler);
        tampon->veriler = NULL;
    }
    pthread_mutex_destroy(&tampon->kilit);
    pthread_cond_destroy(&tampon->dolu_degil);
    pthread_cond_destroy(&tampon->bos_degil);
}

// pthread_cond_timedwait icin simdiki zamana ek_ms ekleyerek zaman siniri uretir.
// Sure doldugunda bekleyen thread'lerin takili kalmadan cikabilmesini saglar.
static struct timespec bekleme_zamani_olustur(int ek_ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ek_ms / 1000;
    ts.tv_nsec += (long)(ek_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L)
    {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    return ts;
}

// Uretici veya ara tuketicinin tampona thread-guvenli sekilde veri eklemesini saglar.
// Tampon doluysa yer acilana kadar bekler; calisma suresi dolarsa -1 dondurur.
int tampon_ekle(SistemDurumu *sistem, SinirliTampon *tampon, int veri, const char *kimlik, int thread_idx)
{
    int tampon_idx = tampon_indeks_bul(sistem, tampon->ad);
    if (g_izleyici != NULL && tampon_idx >= 0)
    {
        kaynak_bekleme_bildir(g_izleyici, thread_idx, tampon_idx);
    }

    // Mutex kilidini alirken gecen bekleme suresini olcup metriklere ekle
    double kilit_bas = simdiki_zaman_ms();
    pthread_mutex_lock(&tampon->kilit);
    double kilit_bekleme = simdiki_zaman_ms() - kilit_bas;

    if (g_izleyici != NULL && tampon_idx >= 0)
    {
        kaynak_alindi_bildir(g_izleyici, thread_idx, tampon_idx);
    }

    pthread_mutex_lock(&sistem->metrikler.kilit);
    sistem->metrikler.toplam_bekleme_ms += kilit_bekleme;
    sistem->metrikler.bekleme_sayisi++;
    pthread_mutex_unlock(&sistem->metrikler.kilit);

    sistem_log(sistem, "Is parcacigi %s, %s tampon kilidini aldi", kimlik, tampon->ad);

    // Tampon doluysa yer acilana kadar (veya durdur bayragi gelene kadar) bloke ol
    if (tampon->adet == tampon->kapasite && !sistem->durdur)
    {
        double bloke_bas = simdiki_zaman_ms();
        while (tampon->adet == tampon->kapasite && !sistem->durdur)
        {
            if (g_izleyici != NULL && tampon_idx >= 0)
            {
                kaynak_birakildi_bildir(g_izleyici, thread_idx, tampon_idx);
            }
            struct timespec sinir = bekleme_zamani_olustur(100);
            pthread_cond_timedwait(&tampon->dolu_degil, &tampon->kilit, &sinir);
            if (g_izleyici != NULL && tampon_idx >= 0)
            {
                kaynak_alindi_bildir(g_izleyici, thread_idx, tampon_idx);
            }
        }
        double bloke_sure = simdiki_zaman_ms() - bloke_bas;

        pthread_mutex_lock(&sistem->metrikler.kilit);
        sistem->metrikler.toplam_bloke_ms += bloke_sure;
        sistem->metrikler.bloke_sayisi++;
        pthread_mutex_unlock(&sistem->metrikler.kilit);
    }

    // Calisma suresi bittiyse kilidi birakip guvenli cikis yap
    if (sistem->durdur)
    {
        sistem_log(sistem, "Is parcacigi %s, %s tampon kilidini birakti", kimlik, tampon->ad);
        if (g_izleyici != NULL && tampon_idx >= 0)
        {
            kaynak_birakildi_bildir(g_izleyici, thread_idx, tampon_idx);
        }
        pthread_mutex_unlock(&tampon->kilit);
        return -1;
    }

    // Dairesel kuyruk (circular buffer) yapisiyla veriyi sona ekle
    tampon->veriler[tampon->son] = veri;
    tampon->son = (tampon->son + 1) % tampon->kapasite;
    tampon->adet++;

    sistem_log(sistem, "%s -> %s tamponuna %d ekledi (doluluk: %d/%d)",
               kimlik, tampon->ad, veri, tampon->adet, tampon->kapasite);

    // Veri bekleyen tuketici varsa uyandir ve kilidi birak
    pthread_cond_signal(&tampon->bos_degil);
    sistem_log(sistem, "Is parcacigi %s, %s tampon kilidini birakti", kimlik, tampon->ad);
    if (g_izleyici != NULL && tampon_idx >= 0)
    {
        kaynak_birakildi_bildir(g_izleyici, thread_idx, tampon_idx);
    }
    pthread_mutex_unlock(&tampon->kilit);
    return 0;
}

// Tuketicinin tampondan thread-guvenli sekilde veri cekip silmesini saglar.
// Tampon bossa yeni veri gelene kadar bekler; calisma suresi dolarsa -1 dondurur.
int tampon_cikar(SistemDurumu *sistem, SinirliTampon *tampon, int *veri, const char *kimlik, int thread_idx)
{
    int tampon_idx = tampon_indeks_bul(sistem, tampon->ad);
    if (g_izleyici != NULL && tampon_idx >= 0)
    {
        kaynak_bekleme_bildir(g_izleyici, thread_idx, tampon_idx);
    }

    // Mutex kilidini alirken gecen bekleme suresini olcup metriklere ekle
    double kilit_bas = simdiki_zaman_ms();
    pthread_mutex_lock(&tampon->kilit);
    double kilit_bekleme = simdiki_zaman_ms() - kilit_bas;

    if (g_izleyici != NULL && tampon_idx >= 0)
    {
        kaynak_alindi_bildir(g_izleyici, thread_idx, tampon_idx);
    }

    pthread_mutex_lock(&sistem->metrikler.kilit);
    sistem->metrikler.toplam_bekleme_ms += kilit_bekleme;
    sistem->metrikler.bekleme_sayisi++;
    pthread_mutex_unlock(&sistem->metrikler.kilit);

    sistem_log(sistem, "Is parcacigi %s, %s tampon kilidini aldi", kimlik, tampon->ad);

    // Tampon bossa veri gelene kadar (veya durdur bayragi gelene kadar) bloke ol
    if (tampon->adet == 0 && !sistem->durdur)
    {
        double bloke_bas = simdiki_zaman_ms();
        while (tampon->adet == 0 && !sistem->durdur)
        {
            if (g_izleyici != NULL && tampon_idx >= 0)
            {
                kaynak_birakildi_bildir(g_izleyici, thread_idx, tampon_idx);
            }
            struct timespec sinir = bekleme_zamani_olustur(100);
            pthread_cond_timedwait(&tampon->bos_degil, &tampon->kilit, &sinir);
            if (g_izleyici != NULL && tampon_idx >= 0)
            {
                kaynak_alindi_bildir(g_izleyici, thread_idx, tampon_idx);
            }
        }
        double bloke_sure = simdiki_zaman_ms() - bloke_bas;

        pthread_mutex_lock(&sistem->metrikler.kilit);
        sistem->metrikler.toplam_bloke_ms += bloke_sure;
        sistem->metrikler.bloke_sayisi++;
        pthread_mutex_unlock(&sistem->metrikler.kilit);
    }

    if (sistem->durdur)
    {
        sistem_log(sistem, "Is parcacigi %s, %s tampon kilidini birakti", kimlik, tampon->ad);
        if (g_izleyici != NULL && tampon_idx >= 0)
        {
            kaynak_birakildi_bildir(g_izleyici, thread_idx, tampon_idx);
        }
        pthread_mutex_unlock(&tampon->kilit);
        return -1;
    }

    // Dairesel kuyrugun basindan veriyi al ve adedi azalt
    *veri = tampon->veriler[tampon->bas];
    tampon->bas = (tampon->bas + 1) % tampon->kapasite;
    tampon->adet--;

    sistem_log(sistem, "%s <- %s tamponundan %d tuketti (doluluk: %d/%d)",
               kimlik, tampon->ad, *veri, tampon->adet, tampon->kapasite);

    // Yer acildigini bekleyen uretici varsa uyandir ve kilidi birak
    pthread_cond_signal(&tampon->dolu_degil);
    sistem_log(sistem, "Is parcacigi %s, %s tampon kilidini birakti", kimlik, tampon->ad);
    if (g_izleyici != NULL && tampon_idx >= 0)
    {
        kaynak_birakildi_bildir(g_izleyici, thread_idx, tampon_idx);
    }
    pthread_mutex_unlock(&tampon->kilit);
    return 0;
}

// Performans olcum sayaclarini sifirlar ve metrik kilidini baslatir.
void metrik_baslat(SistemMetrikleri *metrikler)
{
    memset(metrikler, 0, sizeof(SistemMetrikleri));
    pthread_mutex_init(&metrikler->kilit, NULL);
}

// Deney sonunda olculen tum performans metriklerini ozet tablo olarak yazdirir.
// Deney sonunda olculen tum performans metriklerini ozet tablo olarak yazdirir.
void metrik_yazdir(SistemDurumu *sistem)
{
    double gecen_sn = (simdiki_zaman_ms() - sistem->baslangic_ms) / 1000.0;
    if (gecen_sn <= 0.0)
    {
        gecen_sn = 1.0;
    }

    SistemMetrikleri *m = &sistem->metrikler;
    double ort_bekleme = (m->bekleme_sayisi > 0) ? (m->toplam_bekleme_ms / m->bekleme_sayisi) : 0.0;
    double ort_bloke = (m->bloke_sayisi > 0) ? (m->toplam_bloke_ms / m->bloke_sayisi) : 0.0;
    double throughput = m->toplam_tuketilen / gecen_sn;

    printf("\n--- PERFORMANS OZETI ---\n");
    printf("Calisma Suresi         : %.2f sn\n", gecen_sn);
    printf("Toplam Uretilen        : %ld\n", m->toplam_uretilen);
    printf("Toplam Tuketilen       : %ld\n", m->toplam_tuketilen);
    printf("Verim (Throughput)     : %.2f oge/sn\n", throughput);
    printf("Ortalama Bekleme Suresi: %.4f ms\n", ort_bekleme);
    printf("Toplam Bloke Suresi    : %.2f ms (%ld kez, ort: %.2f ms)\n",
           m->toplam_bloke_ms, m->bloke_sayisi, ort_bloke);
    printf("Kilitlenme Sayisi      : %d\n", m->kilitlenme_sayisi);
    printf("------------------------\n");
}