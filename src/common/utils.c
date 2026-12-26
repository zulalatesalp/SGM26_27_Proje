#include "utils.h"
#include <ctype.h>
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
                strncpy(t->kaynak_tampon, satir, MAX_AD_UZUNLUGU - 1);
                strncpy(t->kimlik, ilk_ok + 1, MAX_AD_UZUNLUGU - 1);
                strncpy(t->hedef_tampon, ikinci_ok + 1, MAX_AD_UZUNLUGU - 1);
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
                    strncpy(t->kaynak_tampon, sol, MAX_AD_UZUNLUGU - 1);
                    strncpy(t->kimlik, sag, MAX_AD_UZUNLUGU - 1);
                }
                else
                {
                    // Sol taraf thread kimligiyse bu bir ureticidir (P1>A)
                    t->tur = TUR_URETICI;
                    strncpy(t->kimlik, sol, MAX_AD_UZUNLUGU - 1);
                    strncpy(t->hedef_tampon, sag, MAX_AD_UZUNLUGU - 1);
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