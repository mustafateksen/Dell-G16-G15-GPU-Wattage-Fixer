<img src="docs/icon.png" width="80" align="right" alt="">

# Dell G16 / G15 GPU Wattage Fixer (DNFix)

Fixes the GPU power limit getting stuck at 25/30/45 W on Dell G16 7630 and G15 5530 laptops.

[Türkçe](#türkçe)

## Background

On these laptops the RTX 40 GPU should run at ~140 W, but it randomly drops to 25, 30 or 45 W (in games, after boot, after sleep) and sometimes stays there until a reboot. This happens on AC, at normal temperatures.

The cause is the laptop's embedded controller (EC). It sends an ACPI D-Notifier (`Notify(GPU, 0xD1..0xD5)`) to the GPU, and the NVIDIA driver applies it as a lower aux power state, which clamps the power limit. Dell describes part of this behavior as "Laptop Mode" ([KB 000215120](https://www.dell.com/support/kbdoc/en-us/000215120)). Setting *D-Notifier Limit* to *D1 (Unlimited)* in NVIDIA's GPUMon removes the cap, which confirms the mechanism. The earlier VBIOS-update workaround no longer helps on BIOS 1.18 and later.

## What it does

DNFix runs in the tray and reads the GPU power limit every 0.5 s. When the limit drops below 75 % of the default (max 100 W), it sets the aux power state back to P0 through `nvapi64.dll`. It also checks right after sleep/resume and AC changes.

It does not restore the limit when:
- the GPU is at or above 95 °C, or
- the battery is discharging while on AC (the adapter is already at its limit).

If the EC keeps re-applying the cap (more than 40 times in 10 minutes), it slows down to one attempt every 10 s.

No driver, service, admin rights, BIOS or firmware changes are involved.

## Usage

1. Download `dnfix.exe` from [Releases](../../releases/latest).
2. Run it and confirm. It copies itself to `%LOCALAPPDATA%\DNFix` and adds a startup entry under `HKCU\...\Run`.
3. Click the tray icon to see the current limit and status. Right-click for: Show, Fix now, Open log, Uninstall, Exit.

Log file: `%LOCALAPPDATA%\DNFix\dnfix.log`

The exe is not code-signed, so SmartScreen may show a warning. Release builds are produced by GitHub Actions from this source, with a SHA-256 file attached.

## Limitations

- It undoes the cap after it happens (within ~0.5 s); it does not stop the EC from sending it.
- It uses an undocumented NvAPI function (`0x48E0847D`). A driver update may break it; the log will show an error if so.
- Tested on Dell G16 7630 with RTX 4070 Laptop GPU, driver 617.14. Reports from other models are welcome in Issues.

## Credits

The mechanism was found by [AmmarSaleh50](https://github.com/AmmarSaleh50) in [dell-g16-g15-laptop-mode-gpu-cap-fix](https://github.com/AmmarSaleh50/dell-g16-g15-laptop-mode-gpu-cap-fix) (MIT). This project is a separate implementation that adds installation, autostart, a tray UI and the safety checks above.

## Building

```sh
x86_64-w64-mingw32-windres res/dnfix.rc -O coff -o dnfix.res.o
x86_64-w64-mingw32-gcc -O2 -s -municode -Wl,--subsystem,windows -o dnfix.exe src/dnfix.c dnfix.res.o \
  -lshell32 -luser32 -ladvapi32 -lole32 -lpowrprof -lgdi32 -lgdiplus -luuid
```

## License

MIT. No warranty; use at your own risk. Not affiliated with Dell or NVIDIA.

---

## Türkçe

Dell G16 7630 ve G15 5530'da GPU güç limitinin 25/30/45 W'ta takılı kalması sorununu giderir.

**Sebep:** Laptopun gömülü denetleyicisi (EC), GPU'ya ACPI üzerinden D-Notifier sinyali gönderiyor; NVIDIA sürücüsü bunu uygulayıp güç limitini düşürüyor. GPUMon'da D-Notifier Limit'i D1 (Unlimited) yapmak sorunu geçici olarak çözüyor. BIOS 1.18 ve sonrasında VBIOS güncellemesi artık işe yaramıyor.

**Çalışma şekli:** Tepside çalışır, limiti 0,5 sn'de bir okur, düştüğünde `nvapi64.dll` üzerinden P0'a geri alır. GPU 95 °C ve üzerindeyse veya adaptör takılıyken pil boşalıyorsa müdahale etmez.

**Kullanım:** Releases'ten `dnfix.exe`'yi indir ve çalıştır. `%LOCALAPPDATA%\DNFix` klasörüne kurulur, Windows açılışında başlar. Tepsi simgesinden durumu görebilir, logu açabilir veya kaldırabilirsin. Yönetici izni gerekmez.

**Teşekkür:** Mekanizmayı bulan [AmmarSaleh50](https://github.com/AmmarSaleh50/dell-g16-g15-laptop-mode-gpu-cap-fix).
