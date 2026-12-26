#include "utils.h"
#include "deadlock.h"
#include <string.h>
#include <unistd.h>

// Programin kullanim bilgisini ekrana yazdirir.
static void kullanim_yazdir(const char *program_adi)
{
    printf("Kullanim: %s <yapilandirma_dosyasi> [-d]\n", program_adi);
    printf("  -d : Deney 3 icin kasitli ters kilit (deadlock) modunu acar\n");
}

int main(int argc, char *argv[])
{
    if (argc < 2)
    {
        kullanim_yazdir(argv[0]);
        return 1;
    }

    const char *config_yolu = argv[1];
    SistemDurumu sistem;

    // Yapilandirma dosyasindan tampon boyutlarini, sureyi ve thread baglantilarini oku
    if (yapilandirma_oku(config_yolu, &sistem) != 0)
    {
        return 1;
    }

    // Komut satirinda -d verildiyse ters kilit test modunu aktif et
    for (int i = 2; i < argc; i++)
    {
        if (strcmp(argv[i], "-d") == 0)
        {
            sistem.ters_kilit_modu = 1;
        }
    }

    metrik_baslat(&sistem.metrikler);
    sistem.baslangic_ms = simdiki_zaman_ms();
    sistem.durdur = 0;

    sistem_log(&sistem, "Sistem baslatildi (dosya: %s, sure: %d sn, tampon: %d, thread: %d, ters_kilit: %s)",
               config_yolu, sistem.calisma_suresi_sn, sistem.tampon_sayisi,
               sistem.is_parcacigi_sayisi, sistem.ters_kilit_modu ? "ACIK" : "KAPALI");

    // Kilitlenme (deadlock) izleyici yapisini ve arka plan thread'ini baslat
    KilitlenmeIzleyici izleyici;
    kilitlenme_izleyici_baslat(&izleyici, &sistem);

    pthread_t izleyici_thread;
    int izleyici_olusturuldu = 0;
    if (pthread_create(&izleyici_thread, NULL, kilitlenme_izle_thread, &izleyici) == 0)
    {
        izleyici_olusturuldu = 1;
    }
    else
    {
        sistem_log(&sistem, "[HATA] Kilitlenme izleyici is parcacigi olusturulamadi");
    }

    // Tum uretici ve tuketici is parcaciklarini olusturup baslat
    pthread_t threadler[MAX_IS_PARCACIGI];
    IsParcacigiArg argumanlar[MAX_IS_PARCACIGI];
    int olusturulan[MAX_IS_PARCACIGI];

    for (int i = 0; i < sistem.is_parcacigi_sayisi; i++)
    {
        argumanlar[i].sistem = &sistem;
        argumanlar[i].bilgi = &sistem.is_parcaciklari[i];
        olusturulan[i] = 0;

        void *(*fonksiyon)(void *) = NULL;
        if (sistem.is_parcaciklari[i].tur == TUR_URETICI)
        {
            fonksiyon = uretici_calis;
        }
        else
        {
            fonksiyon = tuketici_calis;
        }

        if (pthread_create(&threadler[i], NULL, fonksiyon, &argumanlar[i]) != 0)
        {
            sistem_log(&sistem, "[HATA] %s is parcacigi olusturulamadi", sistem.is_parcaciklari[i].kimlik);
            continue;
        }
        olusturulan[i] = 1;
    }

    // Yapilandirmada belirtilen calisma suresi kadar (orn. 60 sn) bekle
    sleep((unsigned int)sistem.calisma_suresi_sn);

    // Sure doldugunda tum thread'lere durma sinyali gonder
    sistem_log(&sistem, "Calisma suresi (%d sn) doldu, is parcaciklari durduruluyor...",
               sistem.calisma_suresi_sn);
    sistem.durdur = 1;

    // Tamponlarda bekleyen tum thread'leri uyandir ki beklemede takili kalmasinlar
    for (int i = 0; i < sistem.tampon_sayisi; i++)
    {
        pthread_mutex_lock(&sistem.tamponlar[i].kilit);
        pthread_cond_broadcast(&sistem.tamponlar[i].dolu_degil);
        pthread_cond_broadcast(&sistem.tamponlar[i].bos_degil);
        pthread_mutex_unlock(&sistem.tamponlar[i].kilit);
    }

    // Tum is parcaciklarinin temiz sekilde sonlanmasini bekle
    for (int i = 0; i < sistem.is_parcacigi_sayisi; i++)
    {
        if (olusturulan[i])
        {
            pthread_join(threadler[i], NULL);
        }
    }

    // Kilitlenme izleyici thread'inin sonlanmasini bekle
    if (izleyici_olusturuldu)
    {
        pthread_join(izleyici_thread, NULL);
    }

    // Olculen performans metriklerini ekrana yazdir
    metrik_yazdir(&sistem);

    // Kilitlenme izleyiciyi ve tampon kaynaklarini temizle
    kilitlenme_izleyici_temizle(&izleyici);
    for (int i = 0; i < sistem.tampon_sayisi; i++)
    {
        tampon_temizle(&sistem.tamponlar[i]);
    }
    pthread_mutex_destroy(&sistem.metrikler.kilit);
    pthread_mutex_destroy(&sistem.log_kilidi);

    return 0;
}