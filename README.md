<div align="center">

# 🛡️ SPARTA Hitboxes Next · Dev 5

**Движковое восстановление исторических хитбоксов, походки, переходов и корпуса приседа для Counter-Strike 1.6 (ReHLDS + ReGameDLL_CS + AMX Mod X 1.10)**

[![Target Engine](https://img.shields.io/badge/ReHLDS-550f2d6-blue?style=flat-square)](https://github.com/rehlds/ReHLDS)
[![Platforms](https://img.shields.io/badge/Platform-Linux%20i386%20%7C%20Windows%20x86-2ea44f?style=flat-square)](#сборка-из-исходников)
[![Build](https://img.shields.io/badge/Version-3.15.0.0--sparta--rewind--dev5-orange?style=flat-square)](CHANGELOG.md)
[![Parity](https://img.shields.io/badge/Win32%20%E2%86%94%20Linux%20QEMU-100%25%20Bit--Parity-brightgreen?style=flat-square)](docs/VERIFICATION_DEV5_RU.md)
[![Avg Build](https://img.shields.io/badge/Bone%20Build-27.97%20%C2%B5s%20avg-informational?style=flat-square)](#производительность-и-телеметрия-cpu)
[![License](https://img.shields.io/badge/License-GPLv2%20%2B%20HL%20Exception-lightgrey?style=flat-square)](LICENSE)

[🇷🇺 Русский](README.md) · [🇬🇧 English](README_EN.md) · [📐 Архитектура](docs/ARCHITECTURE_RU.md) · [⚖️ Сравнение с Garey27](docs/COMPARISON_GAREY27_RU.md) · [🧪 Отчёт верификации](docs/VERIFICATION_DEV5_RU.md)

</div>

---

## 🎯 Зачем создан SPARTA Hitboxes Next

В стандартном **Counter-Strike 1.6 (ReHLDS + ReGameDLL_CS)** лаг-компенсация (`SV_SetupMove`) откатывает **только `origin`** игрока. Всё остальное, от чего зависит реальное положение головы, груди и конечностей на экране стрелка, остаётся в «живом» текущем кадре сервера или вовсе заморожено:

1. **Поза и углы из «будущего»:** сервер проверяет попадание по текущим `sequence`, `frame`, `angles`, `blending` и `usehull`, а не по тем пакетам, которые реально видел стрелок в момент выстрела.
2. **Замороженный `gaitframe = 0` и рассинхрон стрейфа (`gaityaw`):** штатный сервер не воспроизводит клиентскую фазу шага нижней части тела и теряет синхронизацию поворота ног/торса при стрейфах и беге спиной (`±120°`).
3. **Разъезд кастомных скинов:** при выдаче VIP/клановых моделей через `rg_set_user_model` / `cs_set_user_model` многие серверные фиксы оставляют коллизию на штатном `urban`/`leet`, пока клиент рисует кастомный MDL.
4. **Сбитый 200 мс переход анимаций:** при смене анимации (перезарядка, бросок, присед, смена оружия) клиент плавно интерполирует скелет 200 мс **до** наложения нижней походки, а сервер перескакивает мгновенно.
5. **Удар ножом (`TraceHull`) по приседающей цели:** штатный откат не меняет исторический корпус приседа (`usehull`), а прямая мутация `ent->v.mins/maxs/FL_DUCKING` ломает `PM_Move` и приводит к застреваниям.

**SPARTA Hitboxes Next** решает эту задачу системно — в виде связки двух полностью открытых компонентов:
- **`SPARTA Hitboxes Public 1.1.0`** (`src/public/`) — нативный AMXX-модуль + Pawn-плагин, валидирующий SHA-256 и разметку hitgroup кастомных моделей и гарантирующий `packet == collision == member`.
- **`SPARTA Hitboxes Next Dev 5`** (`patch/` + `src/rewind/`) — минимальный, воспроизводимый C++17-патч непосредственно для **ReHLDS** (`550f2d6`), восстанавливающий клиентскую позу, походку, переходы и корпус приседа без мутации физики и без изменения ABI штатного `R_StudioHull`.

---

## ⚡ Чем SPARTA Hitboxes Next Dev 5 лучше Garey27 Hitbox Fixer

> Подробный разбор с доказательствами, логами и честными ограничениями — в [docs/COMPARISON_GAREY27_RU.md](docs/COMPARISON_GAREY27_RU.md).

| Критерий | Garey27 Hitbox Fixer (`2.0.3` / `3.0.1`) | SPARTA Public 1.1.0 + Next Dev 5 |
| --- | --- | --- |
| **Кастомные скины (VIP / клановые MDL)** | В тесте независимого плагина скинов оба оставляли серверу штатный `collision=101`, пока клиент рисовал кастомную модель (`2.0.3`: `0` попаданий, `3.0.1`: `29` со смещённой сеткой вместо `31`). | SHA-256 + проверка hitgroup-разметки: **44 из 46** кастомных моделей SPARTA синхронизированы (`0` расхождений, `31/31` на сетке), 2 сломанные модели безопасно отклонены. |
| **GoldClient: сдвинутая модель (+80, `35 мс` + потеря `1/20`)** | **0 / 3** (попадания не совпадают с видимой моделью). | **3 / 3** по видимой модели и **0 / 3** в пустую линию старого корпуса. |
| **GoldClient: живой стрейф (`gait=3`, `35 мс` + потеря `1/20`)** | **0 / 3** (на скриншоте клиент рисует кастомный скин прямо в прицеле, сервер считает коллизию по `collision=100`). | **3 / 3** по видимой стрейфящейся цели (грудь + голова) и **0 / 3** в пустую линию `origin`. |
| **GoldClient: бег спиной (`±120°` переворот) и боевой 53-костный VIP-скин в приседе** | Не подтверждено на кастомных моделях. | `backflip`: **2 / 3** (выстрелы 1–2 точно в грудь при `vel=+90`); `vip_rbs_ct` (`duck=1`, `pitch=+20°`, `53 → 22` кости): **3 / 3**. |
| **Архитектура и открытость кода** | Внешний Metamod-модуль (`3.0.1` — закрытый бинарник без исходников). | **100% открытый патч ReHLDS** (`git apply --check`), воспроизводимые сборочные скрипты Win32 + Linux i386, штатный ABI `R_StudioHull` сохранён. |
| **Походка, `gaityaw`, `gaitframe` и переходы** | Внешние хуки поверх движка. | Персональный трекер реально отправленных наблюдателю пакетов (`SV_SpartaRecordClientFrame` + `stepGait`), живой `gaitframe`, клиентский порядок `200 мс` slerp **до** походки, защита `gaitsequence=0` (лестница/вода), fallback одиночного пакета при выходе из PVS, `STUDIO_X/Y/Z` `motiontype`. |
| **Нож / `TraceHull` при приседе** | Без прямого доступа к `SV_HullForEntity` внутри ReHLDS. | Исторический `usehull` (с учётом `mp_hullbounds_sets`) в `SV_HullForEntity` + 3D swept-box отсечение, **без мутации** `ent->v.mins/maxs/FL_DUCKING` (`physical=1`). |
| **Оптимизация и телеметрия CPU** | Нет встроенного профилировщика костей/плоскостей. | Отсечение неиспользуемых костей (`53–55 → 22`), кэш плоскостей `SV_SpartaStudioHulls` (`56 680` cache hits), тесный RLE-радиус (`223–257u`), 3D ray-slab тест, живая команда `sv_sparta_hitbox_status` (`avg_build_us=27.97 мкс`). |
| **Безопасность включения** | Активен сразу при загрузке в `metamod/plugins.ini`. | `sv_sparta_hitbox_rewind 0` по умолчанию (нулевая нагрузка, 100% штатный ReHLDS); переключение кваром на лету. |

---

## 🖼️ Визуальные доказательства из реального GoldClient (`35 мс` + потеря `1/20`)

В каждом тесте клиент GoldClient подключался по UDP через локальный эмулятор задержки (`35 мс` в каждую сторону + сброс каждого 20-го серверного пакета), SHA-256 моделей сверены на обеих сторонах, выстрелы логировались в `FireBullets3`, попадания — в `TraceAttack`.

| SPARTA Next Dev 5 — живой стрейф (**3 / 3**) | Garey27 3.0.1 — та же сцена (**0 / 3**) |
| :---: | :---: |
| ![Dev 5 Strafe 3/3](docs/screenshots/strafe-delay-dev5-client.png) | ![Garey27 Strafe 0/3](docs/screenshots/strafe-delay-garey-301-client.png) |
| *`packet=2 collision=2`, `gait_pkts=70`, `pruned_bones=248`, `avg_build_us=36.69 µs`* | *Клиент рисует `sparta_qa_wide`, сервер проверяет `collision=100` → 0 попаданий* |

| Dev 5 — пустая линия `origin` при стрейфе (**0 / 3**) | Dev 5 — боевой 53-костный VIP-скин в приседе (**3 / 3**) |
| :---: | :---: |
| ![Dev 5 Strafe Empty 0/3](docs/screenshots/strafe-delay-empty-client.png) | ![Dev 5 VIP Crouch 3/3](docs/screenshots/vip-crouch-delay-dev5-client.png) |
| *Ни одного фантомного попадания по старому корпусу (`coarse_rej=3`, `exact_rej=23`)* | *`vip_rbs_ct`, `duck=1`, `pitch=+20°`, `53 → 22` кости, `hitgroup=2,2,2`, `avg_build_us=37.80 µs`* |

| Dev 5 — стационарный +80 (**3 / 3**) | Dev 5 — бег спиной `±120°` flip (**2 / 3**) |
| :---: | :---: |
| ![Dev 5 Clear 3/3](docs/screenshots/clear-delay-dev5-client.png) | ![Dev 5 Backflip 2/3](docs/screenshots/backflip-delay-dev5-client.png) |
| *Открытый участок `de_dust2`, `hitgroup=3, 3, 2` (пустой контроль: `0 / 3`)* | *Бег спиной `vel=+90` при `yaw=-90`, выстрелы 1 и 2 точно в грудь (`hitgroup=2`)* |

---

## 🏗️ Архитектура конвейера (Dev 5)

```mermaid
flowchart LR
    A["SV_EmitPacketEntities<br/>SV_SpartaRecordClientFrame"] -->|"По-наблюдательный шаг<br/>stepGait (gaityaw, gaitframe, shield)"| B["Кольцо пакетов 64 кадра<br/>spartaFrameExtras"]
    B -->|"SV_SetupMove (выстрел)"| C["SV_SpartaCapturePose<br/>Пара (older, newer, frac) +<br/>single-packet PVS fallback"]
    C -->|"SV_Move / SV_Move_Point"| D["SV_SpartaTraceRoutes<br/>1) Фильтр owner/trans/group<br/>2) RLE-радиус 223–257u + 3D ray-slab"]
    D -->|"Только при попадании в радиус"| E["SV_SpartaBuildGeometry<br/>1) 22 activeBones (вместо 53–55)<br/>2) 9-way / 2-blend + 200ms slerp<br/>3) Lower-body gait (precomputed mask)"]
    E -->|"Точный 3D ray-slab по AABB хитбоксов"| F["SV_SpartaStudioHulls<br/>Кэш плоскостей на команду<br/>(0 копий bonetransform, ABI R_StudioHull не тронут)"]
    C -->|"Нож / TraceHull / clienttrace=0"| G["SV_HullForEntity<br/>Исторический usehull<br/>(без мутации mins/maxs/FL_DUCKING)"]
```

---

## 🚀 Производительность и телеметрия CPU

В Dev 5 переработан весь горячий путь вычисления костей и плоскостей:
- **Отсечение костей (`activeBones`):** на штатных `urban.mdl` (`53 → 22`), `leet.mdl` (`55 → 22`) и всех 44 кастомных скинах SPARTA (`vip_rbs_*`, `nezhnovip_*`, `spar_*` и др.) обсчитываются **только 22 кости**, реально влияющие на хитбоксы (до **2.5×** меньше RLE-декомпрессии, slerp и матричных умножений).
- **Двухуровневое кэширование на команду стрелка:**
  - `cache_hits` — повторное использование готовых матриц костей и AABB при многолучевых трассировках (дробь M3/XM1014, прострелы, очереди);
  - `plane_hits` — повторное использование готовых `mplane_t` хитбоксов без копирования `bonetransform` и без пересчёта `126` плоскостей.
- **Тесный грубый радиус + 3D ray-slab отсечение:** однократный скан RLE-каналов позиций на карту сжимает радиус с **~2559u** до **223.3–257.1u** (>1000× меньше объём), а двойной 3D slab-тест отсекает промахи **до** построения костей и **до** генерации плоскостей (`14 424` точных отсечений против `7 185` в Dev 3, **2.01×**).

### Замер локального бенчмарка (`qa/bench_dev5.py`, 53-костный VIP-скин `vip_rbs_ct`, 120 команд / 24 360 лучей с 200 мс переходами)

```text
[SPARTA Hitboxes Next] rewind=1 active=1 unlag=1 clienttrace=1.00
  cmds=120 rays=24360 hulls=0 coarse_rej=0 exact_rej=4608
  builds=120 cache_hits=43992 plane_hits=19632 pruned_bones=3720
  build_us=3356 avg_build_us=27.97 transitions=24 single_pkt=0 gait_pkts=0
```

- Среднее время полного построения исторических костей и границ (включая 4-выборочный 9-way blend + 200 мс slerp + походку): **`27.97 мкс`** (`0.028 мс` — менее `0.3%` кадра 100 Hz сервера).
- Отброшено неиспользуемых костей: **`3 720`** (`58.5%` скелета `vip_rbs_ct`).
- Попаданий в кэш плоскостей без пересчёта граней: **`19 632`**.

---

## 📦 Установка, управление и откат на стенде

> [!IMPORTANT]
> Не включайте одновременно **SPARTA Hitboxes Next** и сторонний **Hitbox Fixer** (Garey27) на одном сервере.

1. Сделайте резервную копию исходного движка (`engine_i486.so` для Linux i386 или `swds.dll` для Windows x86).
2. Установите релизный файл движка Dev 5 (из GitHub Releases или собранный из исходников) и при использовании кастомных скинов — связку `SPARTA Hitboxes Public 1.1.0`.
3. Запустите сервер и проверьте маркер сборки командой `version`:
   ```text
   ReHLDS version: 3.15.0.0-sparta-rewind-dev5
   ```
4. По умолчанию `sv_sparta_hitbox_rewind` равен **`0`** (нулевая нагрузка, 100% штатный код ReHLDS). Для активации задайте в `server.cfg` или консоли:
   ```cfg
   sv_unlag 1
   sv_sparta_hitbox_rewind 1
   ```
5. Для контроля работы и CPU на сервере используйте консольные команды (доступны только с консоли сервера):
   ```text
   sv_sparta_hitbox_status
   sv_sparta_hitbox_status reset
   ```
6. **Мгновенный откат без рестарта:** `sv_sparta_hitbox_rewind 0`. **Полный откат:** остановите сервер и верните сохранённый исходный `engine_i486.so` / `swds.dll`.

---

## 🔧 Сборка из исходников

Патч рассчитан на фиксированный коммит **ReHLDS** `550f2d62f13f4ebeb029c1d9d1c212133202611d`:

```bash
git clone https://github.com/rehlds/ReHLDS.git rehlds-sparta
cd rehlds-sparta
git checkout 550f2d62f13f4ebeb029c1d9d1c212133202611d

# Проверка и применение патча
git apply --check ../patch/SPARTA-ReHLDS-Rewind-Candidate.patch
git apply ../patch/SPARTA-ReHLDS-Rewind-Candidate.patch
```

Сборка и unit-тесты (Python 3):
```bash
# C++17 unit-тесты математики позы (MSVC /W4 /WX или Clang/GCC -Wall -Wextra -Werror)
c++ -std=gnu++17 -Wall -Wextra -Werror -fno-rtti -fno-exceptions src/rewind/pose_test.cpp -o pose_test && ./pose_test

# Linux i386 (Zig, с автоматической проверкой ELF PT_LOAD на отсутствие разрывов LLD --rosegment)
python3 src/rewind/build_linux.py ./rehlds-sparta ./out/linux-i386

# Windows x86 (MSVC x86)
python3 src/rewind/build_win.py ./rehlds-sparta ./out/win32
```

---

## 🔬 Проверенные факты и честные границы

### Что подтверждено инструментально
- **Unit-тесты (`pose_test.cpp`):** `PASSED` под **MSVC x86 `/W4 /WX`** и **Zig Clang `-Wall -Wextra -Werror -fno-rtti -fno-exceptions`**.
- **Win32 ↔ Linux i386 QEMU:** **100% побитовое совпадение** по всем позам и всем **12** расширенным сценариям, `0` немаппированных ELF `PT_LOAD`-разрывов, `sv_sparta_qa_trace` отсутствует в релизных бинарниках.
- **Матрица 46 кастомных MDL:** `44/46 synchronized`, `22 880` исторических лучей, `0` расхождений с reference (`!`), `56 680` попаданий в кэш плоскостей, `352/352` совпадений с Dev 4, стенд `32/32` (`0` ошибок AMXX).
- **Реальный GoldClient (`35 мс` + потеря `1/20`):** все 8 прогонов (стационарный, живой стрейф, обратный бег `±120°`, боевой 53-костный VIP-скин в приседе, пустые контроли и контроль Garey27 3.0.1) верифицированы по логам и скриншотам.

### Честные ограничения (что НЕ утверждается)
- Клиентские тесты выполнены в автоматизированном сценарии GoldClient на `127.0.0.1` с сетевым эмулятором, а **не** на живых игроках по интернету и **не** под реальной боевой нагрузкой CPU 32/32.
- Модуль не чинит сломанные MDL без разметки hitgroup и не решает схему, когда сторонний плагин через `AddToFullPack` рисует *разным* наблюдателям *разные* модели на одном игроке.
- В отличие от Metamod-модулей, **Next Dev 5** требует замены бинарника ReHLDS (`engine_i486.so` / `swds.dll`) и пересборки патча при обновлении базового ReHLDS.

---

## 📜 Лицензия и авторство

- Автор разработки: **SPARTA**
- Базовый движок: [ReHLDS](https://github.com/rehlds/ReHLDS) (GPLv2 + Half-Life Engine Special Exception, см. [LICENSE](LICENSE)).
- Все контрольные суммы исходников, патча и релизных сборок зафиксированы в [SHA256SUMS.txt](SHA256SUMS.txt).
