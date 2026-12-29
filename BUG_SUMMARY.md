# PocketNT: known issues and limits, summarized

# PocketNT 已知問題與限制：一份匯總

A summary of what users run into, written from public material only: this repository's issues (164 open on 2026-12-29) and the statements already in `README.md`, `docs/roadmap.md` and `docs/install.md`. Nothing here is new policy: each row points at the issues or the document it came from.

本文只整理公開資料：本倉 2026-12-29 的 164 個 open issue，加上 `README.md` / `docs/roadmap.md` / `docs/install.md` 已寫明的邊界。不是新規則，每一項都標了來源，作者可直接刪改。

---

## 1. What the project already states

| # | English | 中文 |
| --- | --- | --- |
| 1 | Tested on one device only, a Pixel 10 Pro, Windows 11 Pro 26H2, English and Simplified Chinese; other phones are community reports. | 官方只在一台 Pixel 10 Pro（Windows 11 Pro 26H2，英文／簡中）測過，其他機型靠社群回報。 |
| 2 | arm64, Android 10+, about 14 GB free, a Windows 11 license, no root. | 需要 arm64、Android 10+、約 14GB 空間、自備 Windows 11 授權，免 root。 |
| 3 | The app ships no Windows files; it downloads and checks a 6.4 GB image from Microsoft. | App 不含 Windows 檔，安裝時從微軟伺服器下載並校驗 6.4GB 鏡像。 |
| 4 | Not supported: Store and packaged apps (including Windows 11's own Start, taskbar and Settings), printing, AAC audio, Windows firewall and task scheduler. | 不支援：Store 與打包應用（包括 Win11 自家開始選單、taskbar、Settings）、列印、AAC 音效、Windows 防火牆與工作排程。 |
| 5 | Windows' own boundaries (file permissions, restricted tokens, app containers) are kept but not enforced; browser sandboxes protect less than on Windows. | Windows 自身的邊界（檔案權限、受限 token、AppContainer）只保留不檢查，瀏覽器沙箱保護力低於真 Windows。 |
| 6 | x64 and 32-bit x86 both go through Prism; prefer ARM64 builds. | x64 與 32-bit x86 都經 Prism 轉譯；有 ARM64 版優先。 |

---

## 2. Where the reports cluster, as of 2026-12-29

Counting rule: keyword classification of issue **titles** (164 open). One issue can fall into several rows; these are not labels.

| Area | Count | Examples |
| --- | --- | --- |
| Device reports (`[Device]` prefix) | 68 | #313 / #284 / #182 (Vivo Y19s Pro reported repeatedly), #300, #94, #176 |
| GPU / driver / rendering | 17 | #291 (GPU daemon dies on Mali-G610: the Vulkan driver writes to stdout, which is the ring header), #146, #13, #245, #300 |
| Crash / blank screen / killed by Android | 23 | #6 (0xc0000145), #79 (Windows stopped after Android reclaims memory), #99 (session killed 137), #148, #89 |
| Installers / 32-bit / WOW64 | 11 | #253, #258, #251, #288 (0xDEADC0DE), #302 (Error 1410), #260 |
| Program reports (`[Program]` / `[Game]`) | 20 | #342, #332, #311 / #310, #305, #235, #236, #243, #17, #152 |
| Winsock / API semantics | a few, but important | #339 (AcceptEx / GetAcceptExSockaddrs buffer layouts differ, breaking Steam WebUI's loopback WebSocket), #141 (NtDeviceloControlFile 0x47080b not supported; IPv6 bind fails) |
| Input / UI layout | a few | #263, #129, #110 / #277 / #262, #176 / #184 |
| Language / localisation | 3 | #204, #151, #130 |
| Feature requests | many | #320, #282, #124, #91, #247, #156 |

---

## 3. Three things worth saying earlier to reporters

1. **Is the GPU really up?** Without it, WARP renders in software; the "desktop at 15 fps" reports (#137, #238, #86) are usually this. A missing GPU row in Task Manager does not prove the driver came up (#238).
2. **Killed by Android is not a PocketNT crash.** Close other apps before Edge or Chrome; that is the answer already given in #79. Same shape in #99.
3. **32-bit support includes installers.** 32-bit x86 only became usable in 0.2.5; the earlier installer failures were mostly the missing WOW64 half (#251, #253, #258).

---

## 4. 具體幾條例子

1. **GPU 有冇真的用上？** 冇就走 WARP 軟體渲染，「桌面只有 15fps」多是這原因（#137、#238、#86）。Task Manager 冇 GPU 那一行不代表驅動起動失敗（#238）。
2. **被 Android 殺進程 ≠ PocketNT 崩潰。** 開 Edge／Chrome 前先關其他 App，#79 的回覆就是這句；#99 同型。
3. **32-bit 支援是連安裝器一起的。** 0.2.5 之後 32-bit x86 才可用，之前安裝器失敗多是缺 WOW64 那半邊（#251、#253、#258）。

---

## 5. How to keep this file useful

- Re-count the open issues at each release and update the numbers and example numbers; do not copy issue bodies.
- Keep it a pointer document: where a real answer exists in `docs/`, link there instead of repeating it.
- If a section becomes wrong when a limit is lifted (for example printing or AAC), delete the row rather than rephrasing it.

維護方式：每次出新版重數一次 open issue，只更新數字與代表編號，不抄正文；`docs/` 已經有答案的地方改成連過去；某條限制解除就直接刪掉那一行，不要留著改寫。
