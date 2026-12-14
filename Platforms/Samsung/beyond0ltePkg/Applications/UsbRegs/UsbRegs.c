/** @file
  UsbRegs - Exynos 9820 USB clock / PHY / DWC3 register dump (read-only).

  ---------------------------------------------------------------------------
  NEDEN
  ---------------------------------------------------------------------------
  USB aygit-modu surucusu takiliyor: DWC3 yazma kabul ediyor ama saatli bir
  komut hic yurutulmuyor (DEPCMD.CMDACT hic temizlenmiyor, GCTL yazmasi ~1 ms
  blokluyor). Okunabilen her katman dogrulandi (pd-fsys0a acik, iki PHY
  izolasyon biti temiz, PHY resetten cikmis, HS tune oturmus, PMA 0x100 ile
  beslenmis, PLL_SHARED2 400 MHz, mux sel=2, gate zorlanmis, bolucu sifir
  degil). Eksik olan veri, CALISAN firmware'in ayni yazmaclarda biraktigi
  durum.

  Bu uygulama yalnizca o yazmaclari basar. Her erisim 32 bit okuma; hicbir
  yazmac yazilmaz. Sonunda tusa basinca kabuga doner.

  ---------------------------------------------------------------------------
  ADRESLER (fiziksel, 32 bit)
  ---------------------------------------------------------------------------
  CMU_CMU     0x1A240000   USB saatlari (mux/bolucu/gate, PLL_SHARED2)
  CMU_FSYS0A  0x10A00000   FSYS0A blok saatlari ve otomatik saat kapama
  DWC3        0x10C00000   denetleyici (stok DTB: usb@10C00000)
  PHY         0x10B00000   USBCON (stok DTB: phy@10B00000)
  PMU         0x15860000   izolasyon ve guc kesme

  Bu platformun bellek haritasinda (beyond0ltePkg/Library/MemoryMapLib) yalniz
  CMU_CMU ve PMU var. CMU_FSYS0A, PHY ve DWC3 YOK: ilk okumadan once GCD'ye
  eklenip aygit bellegi olarak esleniyorlar, yoksa okuma ceviri hatasi verir
  (sayfa tablosunda karsiligi olmayan adres).

  ---------------------------------------------------------------------------
  EKRAN
  ---------------------------------------------------------------------------
  Konsol 80x25 ve yazi tipi buyutulemiyor (gerekce: B2LGoster.c). Kirk satir
  tek ekrana sigmadigi icin dokum sayfalanir: tus devam eder, ESC cikar.
  Her sayfayi fotografla.
**/

#include <Uefi.h>

#include <Guid/DxeServices.h>
#include <Pi/PiDxeCis.h>

#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#define USBREGS_SURUM  L"v1"

//
// Etiket sutunu "%-26a". Daha uzun bir etiket satiri kaydirir, sorun degil.
//
typedef struct {
  CONST CHAR8    *Etiket;
  UINT32         Adres;
} USB_KAYIT;

STATIC CONST USB_KAYIT  mKayit[] = {
  //
  // CMU_CMU - USB saatlarinin kaynagi.
  //
  { "CMU_CMU+0x0014 PLL_LOCKTIME",       0x1A240014 },
  { "CMU_CMU+0x01A0 PLL_SHARED2_CON0",   0x1A2401A0 },
  { "CMU_CMU+0x1054 MUX_USB.sel",        0x1A241054 },
  { "CMU_CMU+0x1848 DIV_USB.ratio",      0x1A241848 },
  { "CMU_CMU+0x2064 GATE_USB.manual",    0x1A242064 },

  //
  // CMU_FSYS0A - FSYS0A blogu: PLL secimi, otomatik saat kapama, gate'ler.
  //
  { "CMU_FSYS0A+0x0120 PLL_CON0",        0x10A00120 },
  { "CMU_FSYS0A+0x0128 PLL_AUTOCG",      0x10A00128 },
  { "CMU_FSYS0A+0x2014",                 0x10A02014 },
  { "CMU_FSYS0A+0x2018",                 0x10A02018 },
  { "CMU_FSYS0A+0x201C",                 0x10A0201C },
  { "CMU_FSYS0A+0x2020",                 0x10A02020 },
  { "CMU_FSYS0A+0x2024",                 0x10A02024 },
  { "CMU_FSYS0A+0x2028",                 0x10A02028 },
  { "CMU_FSYS0A+0x202C",                 0x10A0202C },
  { "CMU_FSYS0A+0x2030",                 0x10A02030 },
  { "CMU_FSYS0A+0x3000",                 0x10A03000 },
  { "CMU_FSYS0A+0x3020",                 0x10A03020 },
  { "CMU_FSYS0A+0x3028",                 0x10A03028 },
  { "CMU_FSYS0A+0x302C",                 0x10A0302C },
  { "CMU_FSYS0A+0x3030",                 0x10A03030 },

  //
  // DWC3 denetleyicisi.
  //
  { "DWC3+0xC110 GCTL",                  0x10C0C110 },
  { "DWC3+0xC118 GSTS",                  0x10C0C118 },
  { "DWC3+0xC120 GSNPSID",               0x10C0C120 },
  { "DWC3+0xC200 GUSB2PHYCFG",           0x10C0C200 },
  { "DWC3+0xC2C0 GUSB3PIPECTL",          0x10C0C2C0 },
  { "DWC3+0xC700 DCFG",                  0x10C0C700 },
  { "DWC3+0xC704 DCTL",                  0x10C0C704 },
  { "DWC3+0xC70C DSTS",                  0x10C0C70C },

  //
  // USBCON PHY'si. Offsetler S5E9830Pkg/Library/PlatformUsbfnLib/
  // PlatformUsbRegisters.h ile ayni (9820'de taban 0x10B00000, 9830'da
  // 0x10C00000 - ayni blok, 0x100000 kaymis).
  //
  { "PHY+0x00 VER",                      0x10B00000 },
  { "PHY+0x04 LINK_CTRL",                0x10B00004 },
  { "PHY+0x20 CLKRST",                   0x10B00020 },
  { "PHY+0x48 COMBO_PMA",                0x10B00048 },
  { "PHY+0x50 UTMI",                     0x10B00050 },
  { "PHY+0x54 HSP",                      0x10B00054 },
  { "PHY+0x58 HSP_TUNE",                 0x10B00058 },
  { "PHY+0x5C HSP_TEST",                 0x10B0005C },

  //
  // PMU: izolasyon (bit0 = 1 ise PHY izolasyonda) ve pd-fsys0a.
  //
  { "PMU+0x0704 USBDP_PHY_CTRL",         0x15860704 },
  { "PMU+0x072C USBDRD_PHY_CTRL",        0x1586072C },
  { "PMU+0x2200 PD_FSYS0A_CFG",          0x15862200 },
  { "PMU+0x2204 PD_FSYS0A_STAT",         0x15862204 }
};

STATIC EFI_DXE_SERVICES  *mDs;          // yapilandirma tablosundan
STATIC UINTN              mSatir;       // bu sayfada basilmiş satir sayisi
STATIC UINTN              mSatirLimiti; // bu sayfaya siga satir
STATIC UINTN              mSayfa;
STATIC BOOLEAN            mSayfalama;   // konsol girisi yoksa kapanir
STATIC BOOLEAN            mDur;         // ESC ile iptal

/**
  Tusa basana kadar bekle. Konsol girisi yoksa FALSE doner.
**/
STATIC
BOOLEAN
TusBekle (
  OUT EFI_INPUT_KEY  *Tus
  )
{
  EFI_STATUS  Durum;
  UINTN       Olay;

  if ((gST->ConIn == NULL) || (gST->ConIn->WaitForKey == NULL)) {
    return FALSE;
  }

  Durum = gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Olay);
  if (EFI_ERROR (Durum)) {
    return FALSE;
  }

  Durum = gST->ConIn->ReadKeyStroke (gST->ConIn, Tus);
  return (BOOLEAN)!EFI_ERROR (Durum);
}

/**
  Tek satir basar ve sayfa sinirini yonetir.
**/
STATIC
VOID
SatirBas (
  IN CONST CHAR16  *Bicim,
  ...
  )
{
  VA_LIST  Isaret;
  CHAR16   Tampon[128];

  VA_START (Isaret, Bicim);
  UnicodeVSPrint (Tampon, sizeof (Tampon), Bicim, Isaret);
  VA_END (Isaret);

  gST->ConOut->OutputString (gST->ConOut, Tampon);
  mSatir++;

  if (mSayfalama && (mSatir >= mSatirLimiti)) {
    //
    // Sayfa doldu. Cagiran taraf devam edip etmeyecegini bilmiyor; karar
    // mDur'da. Ekran burada temizlenir ve baslik yeniden basilir.
    //
    EFI_INPUT_KEY  Tus;

    gST->ConOut->OutputString (gST->ConOut, L"\r\n-- tus: devam, ESC: cikis --\r\n");

    if (!TusBekle (&Tus)) {
      //
      // Konsol girisi yok: sayfalamayi kapat, kaydirarak bas. Veri kaybi
      // olmasin diye ekran temizlenmiyor.
      //
      mSayfalama = FALSE;
      return;
    }

    if (Tus.ScanCode == SCAN_ESC) {
      mDur = TRUE;
      return;
    }

    gST->ConOut->SetAttribute (gST->ConOut, EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
    gST->ConOut->ClearScreen (gST->ConOut);
    mSatir = 0;
    mSayfa++;
    SatirBas (
      L"USBREGS %s - USB CMU/PHY/DWC3, salt okunur - sayfa %d\r\n",
      USBREGS_SURUM,
      (UINT32)mSayfa
      );
  }
}

/**
  Konsolun satir sayisini ogren. Bilinmiyorsa 80x25 varsayilir.
**/
STATIC
VOID
EkranBoyutu (
  VOID
  )
{
  UINTN  Kolon;
  UINTN  Satir;

  mSatirLimiti = 23;

  if ((gST->ConOut->Mode == NULL) || (gST->ConOut->Mode->Mode < 0)) {
    return;
  }

  if (EFI_ERROR (
        gST->ConOut->QueryMode (
                          gST->ConOut,
                          gST->ConOut->Mode->Mode,
                          &Kolon,
                          &Satir
                          )
        ))
  {
    return;
  }

  //
  // Son iki satiri "devam/cikis" komutu ve tasma payi icin ayir.
  //
  if (Satir >= 10) {
    mSatirLimiti = Satir - 2;
  }
}

/**
  DXE servis tablosunu bul.

  DxeServicesTableLib DXE_DRIVER'a ait oldugu icin UEFI uygulamasi onu
  kullanamaz. DxeMain tabloyu gEfiDxeServicesTableGuid ile yapilandirma
  tablosuna da koyuyor; MMIO eslemesi icin gDS'ye bu yoldan ulasiyoruz.
**/
STATIC
EFI_DXE_SERVICES *
DxeServisleri (
  VOID
  )
{
  UINTN  Indeks;

  if (gST->ConfigurationTable == NULL) {
    return NULL;
  }

  for (Indeks = 0; Indeks < gST->NumberOfTableEntries; Indeks++) {
    if (CompareGuid (
          &gST->ConfigurationTable[Indeks].VendorGuid,
          &gEfiDxeServicesTableGuid
          ))
    {
      return (EFI_DXE_SERVICES *)gST->ConfigurationTable[Indeks].VendorTable;
    }
  }

  return NULL;
}

/**
  Bir MMIO araligini okunabilir hale getir.

  Bu platformun bellek haritasinda USB bloklari yok (MemoryMapLib yalnizca bir
  surucunun ihtiyac duydugu bolgeleri listeliyor), yani MMU'da karsiliklari
  yok ve ham okuma ceviri hatasi verir. Sirayla:

    1) AddMemorySpace        bolgeyi GCD'ye MemoryMappedIO olarak tanitir
    2) AllocatePages         bolgeyi MMIO olarak ayirir (bellek haritasinda
                             gorunur, RAM'e verilmez)
    3) SetMemorySpaceAttributes  sayfa tablolarini aygit bellegi (UC) olarak
                             programlar; ARM'da eksik ara tablolar burada
                             ayrilir

  Ilk ikisinin ACCESS_DENIED donmesi normaldir (bolge zaten tanimli). Hicbiri
  basarisiz olsa bile okuma denenir: bolge zaten eslenmis olabilir.
**/
STATIC
VOID
MmioHaritala (
  IN CONST CHAR8  *Ad,
  IN UINT32        Taban,
  IN UINT32        Boyut
  )
{
  EFI_STATUS            Durum;
  EFI_PHYSICAL_ADDRESS  Adres;
  UINTN                 Sayfa;

  Sayfa = EFI_SIZE_TO_PAGES ((UINTN)Boyut);

  if (mDs == NULL) {
    SatirBas (L"UYARI %a: DXE servis tablosu yok, esleme yapilamadi\r\n", Ad);
    return;
  }

  Durum = mDs->AddMemorySpace (
                 EfiGcdMemoryTypeMemoryMappedIo,
                 Taban,
                 Boyut,
                 EFI_MEMORY_UC
                 );
  if (EFI_ERROR (Durum) && (Durum != EFI_ACCESS_DENIED)) {
    SatirBas (L"UYARI %a: AddMemorySpace %r\r\n", Ad, Durum);
  }

  Adres = Taban;
  Durum = gBS->AllocatePages (AllocateAddress, EfiMemoryMappedIO, Sayfa, &Adres);
  if (EFI_ERROR (Durum) && (Durum != EFI_ACCESS_DENIED) && (Durum != EFI_NOT_FOUND)) {
    SatirBas (L"UYARI %a: AllocatePages %r\r\n", Ad, Durum);
  }

  Durum = mDs->SetMemorySpaceAttributes (Taban, Boyut, EFI_MEMORY_UC);
  if (EFI_ERROR (Durum)) {
    SatirBas (L"UYARI %a: SetMemorySpaceAttributes %r (yine de okunuyor)\r\n", Ad, Durum);
  }
}

/**
  Tek bir yazmaci oku ve bas.
**/
STATIC
VOID
KayitYaz (
  IN CONST USB_KAYIT  *Kayit
  )
{
  UINT32  Deger;

  if (mDur) {
    return;
  }

  Deger = MmioRead32 ((UINTN)Kayit->Adres);

  SatirBas (
    L"%-26a 0x%08x = 0x%08x\r\n",
    Kayit->Etiket,
    Kayit->Adres,
    Deger
    );
}

EFI_STATUS
EFIAPI
UsbRegsEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_INPUT_KEY  Tus;
  UINTN          Indeks;

  (VOID)ImageHandle;
  (VOID)SystemTable;

  if ((gST == NULL) || (gST->ConOut == NULL)) {
    return EFI_UNSUPPORTED;
  }

  EkranBoyutu ();
  mDs = DxeServisleri ();

  mSayfalama = TRUE;
  mDur       = FALSE;
  mSayfa     = 0;
  mSatir     = 0;

  gST->ConOut->SetAttribute (gST->ConOut, EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
  gST->ConOut->ClearScreen (gST->ConOut);
  mSayfa++;
  SatirBas (
    L"USBREGS %s - USB CMU/PHY/DWC3, salt okunur - sayfa %d\r\n",
    USBREGS_SURUM,
    (UINT32)mSayfa
    );

  MmioHaritala ("CMU_CMU",    0x1A240000, 0x00008000);
  MmioHaritala ("CMU_FSYS0A", 0x10A00000, 0x00004000);
  MmioHaritala ("DWC3",       0x10C00000, 0x00010000);
  MmioHaritala ("PHY",        0x10B00000, 0x00001000);
  MmioHaritala ("PMU",        0x15860000, 0x00004000);

  for (Indeks = 0; Indeks < ARRAY_SIZE (mKayit); Indeks++) {
    KayitYaz (&mKayit[Indeks]);
    if (mDur) {
      gST->ConOut->OutputString (gST->ConOut, L"\r\nIptal: kabuga donuluyor.\r\n");
      return EFI_SUCCESS;
    }
  }

  //
  // Son mesajlar sayfa sonuna denk gelip fazladan tus istemesin.
  //
  mSayfalama = FALSE;

  SatirBas (L"\r\n%d kayit okundu, hicbiri yazilmadi.\r\n", (UINT32)ARRAY_SIZE (mKayit));
  SatirBas (L"Tusla kabuga don.\r\n");

  TusBekle (&Tus);

  return EFI_SUCCESS;
}
