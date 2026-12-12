# SPARTA Hitboxes MM

**Counter-Strike 1.6** · Metamod-R · Windows x86 / Linux i386

[**Скачать 0.8.0-rc6**](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc6/SPARTA_Hitboxes_MM_0.8.0-rc6.zip) · [Исходники](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc6/SPARTA_Hitboxes_MM_0.8.0-rc6_source.zip) · [Изменения](CHANGELOG.md) · [Проверки](docs/VERIFICATION_MM_RU.md) · [English](README_EN.md)

Игрок стрейфит вправо, резко уходит влево и приседает. В момент выстрела сервер может считать, что ноги и корпус всё ещё развёрнуты по старому направлению.

SPARTA Hitboxes MM восстанавливает позу игрока по сетевым снимкам, отправленным стрелку, и проверяет попадание по хитбоксам модели. Это важно при стрельбе по краю силуэта, где даже небольшое смещение может изменить результат.

Модуль работает на штатном ReHLDS. Разброс, урон и прострелы остаются прежними.

## Видеотест с модулем и без него

[![Стрейф на de_dust2. Слева модуль выключен, справа включён](docs/assets/rc6-video.png)](https://youtu.be/-sPexzhMHgM)

[**Смотреть на YouTube · 42 с**](https://youtu.be/-sPexzhMHgM) · [Скачать MP4 · 1080p](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc6/SPARTA-Hitboxes-RC6.mp4)

- [0:15](https://youtu.be/-sPexzhMHgM?t=15) — повтор третьего выстрела. В двух записях бот оказался в разных точках.
- [0:23](https://youtu.be/-sPexzhMHgM?t=23) — отдельный тест на модели, у которой скелет и хитбоксы намеренно смещены на 80 игровых единиц.

## Что исправлено в RC6

- При резкой смене стрейфа поворот ног рассчитывается по тому, куда игрок сместился между двумя снимками.
- Приседание и подъём больше не добавляют лишний шаг из-за изменения высоты модели.
- Исправлен расчёт шага при движении назад и при больших интервалах между снимками.
- При смене анимации модуль сохраняет предыдущую позу до начала новой. Если доступен один снимок, анимация прыжка продолжается по времени.

**Обновление с RC5.** Остановите сервер, замените файл модуля и запустите сервер снова. Конфиг менять не нужно.

## Установка

Понадобятся Metamod-R, ReHLDS с API 3.15 и ReGameDLL_CS с поддержкой пометки оружейных трасс. AMX Mod X и ReAPI необязательны.

1. Остановите сервер и отключите другие исправления хитбоксов. При переходе с Unified верните штатный ReHLDS.
2. Из папки `windows` или `linux` в архиве скопируйте каталог `cstrike` в корень сервера.
3. Добавьте в `cstrike/addons/metamod/plugins.ini` одну строку для своей системы.

| Система | Строка в `plugins.ini` |
| --- | --- |
| Windows x86 | `win32 addons/sparta_hitboxes/sparta_hitboxes_mm.dll` |
| Linux i386 | `linux addons/sparta_hitboxes/sparta_hitboxes_mm_i386.so` |

Запустите сервер. В `meta list` у модуля должен быть статус `RUN`, в `sparta_hb_status` — `active=1`. Для восстановления позы по сети нужен `sv_unlag 1`.

**Кастомные модели.** Модуль берёт MDL по серверному `modelindex`. Если плагин меняет только внешний вид скина для зрителя, сервер продолжит проверять попадания по прежней модели.

**AMXX Fun.** При стандартных зонах попадания добавьте `sparta_hb_native_supercede 1` в `server.cfg`. Если плагины меняют зоны через `set_user_hitzones`, оставьте `0`.

[Настройки и сборка](src/metamod/README.md) · [Как сообщить об ошибке](https://github.com/vipclient/SPARTA-Hitboxes-Next/issues)

Автор — **SPARTA**.
