![SPARTA Hitboxes Next — иллюстрация зон попадания](docs/assets/sparta-hitboxes-unified.webp)

# SPARTA Hitboxes Next

**Один модуль Metamod-R для штатного ReHLDS.** SPARTA Hitboxes MM проверяет оружейные трассы по хитбоксам серверного MDL. Если история стрелка содержит подходящий сетевой снимок, модуль также восстанавливает позу на момент выстрела. Замена движка, патчи, AMXX и ReAPI не нужны.

[Скачать SPARTA Hitboxes MM v0.8.0-rc2](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.8.0-rc2) · [Установка и сборка](src/metamod/README.md) · [Результаты проверки](docs/VERIFICATION_MM_RU.md) · [English](README_EN.md)

## Установка

| Windows x86 | Linux i386 |
| --- | --- |
| `sparta_hitboxes_mm.dll` | `sparta_hitboxes_mm_i386.so` |

Скопируйте один файл в `cstrike/addons/sparta_hitboxes/`, добавьте его в `addons/metamod/plugins.ini` и перезапустите сервер. Нужны Metamod-R, ReHLDS с API 3.15 и ReGameDLL_CS. Проверьте `RUN` в `meta list` и `active=1` в `sparta_hb_status`.

## Что важно

- Физический корпус, разброс оружия и правила пробития стен остаются штатными.
- Модуль использует модель, назначенную сервером для коллизии. Скины, подменённые только в отрисовке у конкретного зрителя, не обязательно совпадут с общими зонами попадания.
- Если другой хук уже переопределил результат трассы в Metamod, модуль сохраняет этот результат. Проверка на стенде и подтверждение на боевом сервере описаны отдельно.

## Предыдущая версия

[Dev 7.1 Unified](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.7.1-dev7.1) заменяла файл движка, работала без Metamod и сама назначала проверенные MDL. При переходе на MM верните штатный ReHLDS. Не запускайте оба варианта вместе. [Руководство по Unified](docs/INSTALL_RU.md) · [История изменений](CHANGELOG.md)

Автор — **SPARTA**.
