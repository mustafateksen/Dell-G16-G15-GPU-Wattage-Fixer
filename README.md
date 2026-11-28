<p align="center">
  <img src="docs/icon.png" width="112" alt="DNFix">
</p>

<h1 align="center">DNFix</h1>

<p align="center">
  <b>Your RTX 40 laptop GPU stuck at 30 W? One click, fixed.</b><br>
  For Dell G15 5530 / G16 7630 and other laptops hit by Dell's "Laptop Mode" GPU power cap.
</p>

<p align="center">
  <a href="../../releases/latest"><b>⬇ Download dnfix.exe</b></a> ·
  <a href="#türkçe">Türkçe</a>
</p>

<p align="center">
  <img src="docs/screenshot.png" width="300" alt="DNFix panel">
</p>

---

## The problem

Your GPU should run at **~140 W**. Randomly — mid-game, after boot, after sleep — it drops to **25, 30 or 45 W** and FPS collapses. It's on AC, on a desk, temperatures are fine. Sometimes it recovers, sometimes it's stuck until you reboot.

It's not the NVIDIA driver and it's not thermals. The laptop's **embedded controller (EC)** sends an ACPI **D-Notifier** (`Notify(GPU, 0xD1..0xD5)`) to the GPU. The NVIDIA driver obeys and drops the GPU to a lower aux power state, clamping its power limit. Dell calls this ["Laptop Mode"](https://www.dell.com/support/kbdoc/en-us/000215120). BIOS updates, drivers, ISH/DTT tweaks and Dell support haven't fixed it.

## What DNFix does

DNFix sits in your tray and watches the GPU power limit. The moment the EC clamps it, DNFix puts the GPU back to full power — usually within half a second.

- ⚡ **One click.** Double-click the exe, press *Yes*. No admin rights, no driver, no service.
- 🔁 **Always on.** Starts with Windows. Re-checks instantly after sleep and AC changes.
- 🛡️ **Safe by design.** Steps back if the GPU hits **95 °C**, or if your battery is draining while plugged in (adapter already maxed out). Backs off if the EC keeps fighting.
- 🧩 **Touches nothing permanent.** No BIOS, no firmware, no Secure Boot changes. Anti-cheat friendly. Uninstall from the tray and it's gone.

## How to use

1. Download **`dnfix.exe`** from [Releases](../../releases/latest).
2. Double-click → **Yes**. The panel pops up and an icon appears next to your clock.
3. That's it. Play your games.

| Tray icon | What it does |
|---|---|
| **Click** | Opens the panel: current GPU power limit, status, temperature, fixes so far |
| **Right-click** | Show · Fix now · Open log · Uninstall · Exit |
| **Hover** | Quick tooltip: limit and temperature |

**Panel colors**

- 🟢 **Korunuyor** (protected): full power
- 🔴 **Kilit aktif** (cap active): EC clamped the GPU, DNFix is fixing it
- 🟠 **Sıcak, bekliyor / Adaptör sınırda**: a safety guard is holding off on purpose

Log: `%LOCALAPPDATA%\DNFix\dnfix.log`. Every fix is a line like `Kilit kaldirildi: 45 W -> 140 W OK`.

> **Windows SmartScreen** may warn because the exe isn't code-signed. Click *More info → Run anyway*. The exe in Releases is built by GitHub Actions straight from this source, with its SHA-256 attached — you can check it or build it yourself.

## Compatibility

| Laptop | GPU | Status |
|---|---|---|
| Dell G16 7630 | RTX 4070 Laptop | ✅ Tested (driver 617.14) |
| Dell G15 5530 | RTX 40 series | Should work — please report |
| Alienware m16 R1 & other Dell RTX 40 | — | Unknown — please report |

Tried it on another model? [Open an issue](../../issues) with your laptop, GPU, driver version and the log.

## How it works

```
Dell EC ──ACPI Notify 0xD2..0xD5──▶ NVIDIA driver ──▶ aux power state P1..P4 ──▶ 25/30/45 W
                                                         ▲
DNFix ── nvapi64.dll (0x48E0847D, index 99) ─────────────┘  back to P0 = full power
```

DNFix reads the enforced power limit via NVML every 0.5 s. When it falls below 75 % of the default limit (max 100 W), it calls NVIDIA's internal aux-power setter through `nvapi64.dll` with an out-of-range index, which leaves the state at **P0**. This is exactly what NVIDIA's internal GPUMon does with *D-Notifier Limit = D1 (Unlimited)*.

## Limitations

- DNFix **reacts** to the cap; it can't stop the EC from sending it. Each cap is undone in about 0.5 s.
- It relies on an **undocumented** NvAPI interface. A future NVIDIA driver could break it; the log will tell you.
- If your cap comes from a real power or heat limit, the safety guards will (correctly) leave it alone.

## Credits

The mechanism — EC → D-Notifier → `NV2080_CTRL_CMD_PERF_SET_AUX_POWER_STATE`, NvAPI id `0x48E0847D`, index 99 → P0 — was reverse-engineered by **[AmmarSaleh50](https://github.com/AmmarSaleh50)** in [dell-g16-g15-laptop-mode-gpu-cap-fix](https://github.com/AmmarSaleh50/dell-g16-g15-laptop-mode-gpu-cap-fix) (MIT). Huge thanks. DNFix is an independent implementation that turns it into a one-click tray app with safety guards.

## Build

```sh
x86_64-w64-mingw32-windres res/dnfix.rc -O coff -o dnfix.res.o
x86_64-w64-mingw32-gcc -O2 -s -municode -Wl,--subsystem,windows -o dnfix.exe src/dnfix.c dnfix.res.o \
  -lshell32 -luser32 -ladvapi32 -lole32 -lpowrprof -lgdi32 -lgdiplus -luuid
```

## License

MIT. Provided as-is, use at your own risk. Not affiliated with Dell or NVIDIA.

---

## Türkçe

**Dell G15 5530 / G16 7630'da GPU 30 W'a mı kilitleniyor? Tek tıkla düzelt.**

Ekran kartın ~140 W'ta çalışması gerekirken oyun ortasında, açılışta ya da uykudan sonra rastgele **25/30/45 W'a** düşüyor, FPS çöküyor. Adaptör takılı, laptop masada, sıcaklıklar normal.

**Sebep:** Laptopun gömülü denetleyicisi (EC), GPU'ya ACPI üzerinden **D-Notifier** sinyali gönderiyor; NVIDIA sürücüsü bunu uygulayıp GPU'yu düşük güç kademesine indiriyor. Dell buna "Laptop Mode" diyor. BIOS, sürücü ve Dell desteği çözmedi.

**DNFix:** Saatin yanında durur, kilit geldiği an (~0,5 sn) GPU'yu tam güce geri alır.

**Kurulum:**
1. [Releases](../../releases/latest)'ten **`dnfix.exe`**'yi indir.
2. Çift tıkla → **Evet**. Panel açılır, saatin yanına simge gelir. Yönetici izni gerekmez, Windows'la başlar.
3. Simgeye tıkla → panel. Sağ tık → Göster · Şimdi düzelt · Logu aç · Kaldır · Çıkış.

**Güvenlik:** GPU 95 °C'yi geçerse veya adaptör takılıyken pil boşalıyorsa müdahale etmez. BIOS'a, firmware'e, Secure Boot'a dokunmaz; anti-cheat ile sorun çıkarmaz.

SmartScreen uyarısı çıkarsa: *Ek bilgi → Yine de çalıştır*. Exe, GitHub Actions ile doğrudan bu koddan derlenir.

**Teşekkür:** Mekanizmayı bulan [AmmarSaleh50](https://github.com/AmmarSaleh50/dell-g16-g15-laptop-mode-gpu-cap-fix).
