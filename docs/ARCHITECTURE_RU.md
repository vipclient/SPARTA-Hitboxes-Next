# Архитектура SPARTA Hitboxes Next (Dev 5)

## 1. Почему стандартный ReHLDS + ReGameDLL промахивается по движущейся цели

Во время выстрела игрока (`SV_RunCmd → SV_SetupMove`) стандартный ReHLDS находит пару исторических кадров `(nextFrame, frame)` по времени `targettime = realtime - latency - interp + sv_unlagpush`, интерполирует `origin` и временно перелинковывает `edict_t` цели.

При этом на стороне сервера остаются **пять источников рассинхрона** с тем, что реально видел клиент:
1. **`SV_StudioSetupBones` читает живые `pev->sequence`, `pev->frame`, `pev->angles`, `pev->blending`**, а не исторические поля из `entity_state_t`, отправленных стрелку.
2. **Нижняя походка (`gaitframe`) в `ReGameDLL_CS` прибита к кадру `0`** (`StudioCalcRotations(..., 0, 0)` в `animation.cpp:1154`), а поворот корня `UTIL_GetPlayerGaitYaw` берётся из текущего состояния сервера.
3. **200 мс slerp-переход** между последовательностями клиент выполняет в `CStudioModelRenderer::StudioSetupBones` **до** наложения нижней походки; сервер этого перехода не делает вообще.
4. **При выходе цели из PVS в более новом кадре (`pnextstate == nullptr`)** ReHLDS откатывает `origin` к `a->origin`, но наивный откат поз сбрасывается в живую позу.
5. **Физический корпус приседа (`usehull`)** для ножа (`head_hull`) и `FTRACE_SIMPLEBOX` остаётся в живом состоянии; наивная подмена `ent->v.mins/maxs/FL_DUCKING` опасна для `PM_Move` и триггеров.

## 2. Как работает конвейер Dev 5

### Шаг 1. По-наблюдательный трекер походки (`SV_SpartaRecordClientFrame`)
Непосредственно перед `SV_EmitPacketEntities` (в `sv_main.cpp`) сервер фиксирует по каждому реально отправленному игроку пакету:
- `gaitYaw` и `gaitFrame` через точную клиентскую машину состояний `sparta_pose::stepGait` (`StudioEstimateGait` → `CalculateYawBlend` с переворотом `±120°` при беге спиной → `StudioProcessGait`);
- исторический флаг щита `gamestate == 1`.

Идентичность защищена четвёркой `(spawncount, observer->userid, target->userid, modelindex)` и детектором телепорта `SV_UnlagCheckTeleport`. Информация о последовательности походки читается через `SV_SpartaEnsureEnvelope` за 2 сравнения кэша.

### Шаг 2. Захват пары исторических поз (`SV_SpartaCapturePose`)
Внутри `SV_SetupMove` для каждого отмотанного игрока фиксируется пара `(older, newer, frac, olderTime, newerTime, targetTime)` с подмешиванием сохранённых `gaitYaw`/`gaitFrame`/`skipShield` из кольца `spartaFrameExtras[obsSlot][ring][targetSlot]`. При `pnextstate == nullptr` сохраняется одиночный снимок `(a, a, 0.0)`.

### Шаг 3. Двухэтапное пространственное отсечение (`world_pose.inl`)
`SpartaTraceScope` (RAII) разделяет точечные пули (`g_spartaBulletRay`) и трассировки корпусом (`g_spartaHullTrace`: нож `head_hull`, `FTRACE_SIMPLEBOX`, `sv_clienttrace == 0`), гарантируя, что вложенные трассировки плагинов не унаследуют чужую позу.

Перед обходом дерева `SV_ClipToLinksWithPose`:
1. Отфильтровываются `passedict`, `owner`, `ignoretrans`, `groupinfo`.
2. Для пуль проверяется **грубый радиус** (`SV_SpartaCoarseBounds`: однократный RLE-скан позиций даёт `223–257u`) + двойной 3D ray-slab тест `segmentIntersectsBounds` (запас `0.0625 > DIST_EPSILON`). Дальние игроки отсекаются **до** построения единой кости.
3. Только для кандидатов на луче строится (или берётся из кэша команды) точный AABB всех хитбоксов, и повторный 3D ray-slab отсекает промахи **до** `SV_SpartaStudioHulls`.
4. Для `g_spartaHullTrace` используется 3D swept-box тест `segmentIntersectsExpandedBounds` (разность Минковского) + исторический `player_mins[hull]`/`player_maxs[hull]` в `SV_HullForEntity` без мутации `entvars`.

### Шаг 4. Построение костей с отсечением и кэш плоскостей (`studio_pose.inl`)
1. **`SV_SpartaEnsureEnvelope` (один раз на модель на карту):**
   - проверяет целостность `studiohdr_t`, `bone.parent`, `bonecontroller`, `hitbox.bone`;
   - строит компактную топологическую цепочку `activeBones` (только кости с хитбоксами и их предки: `53–55 → 22` кости);
   - предвычисляет битовую маску нижней части тела `lowerMask` (`Bip01 Spine` / `Bip01 Pelvis`);
   - сканирует RLE-каналы позиций по `activeBones` для точного грубого радиуса.
2. **`SV_SpartaBuildGeometry` (один раз на цель за команду стрелка):**
   - интерполирует углы, `gaitYaw`, циклический `gaitFrame`, `controllers`, `blends` и верхний `frame` (не замораживая верхний `frame` при смене `gait`);
   - семплирует 9-way / 4-blend / 2-blend / 1-blend анимацию только по `activeBones` с поддержкой `STUDIO_X/Y/Z` `motiontype`;
   - при наличии смены `sequence` за последние `200 мс` дотягивает `prevFrame` и выполняет `SV_SpartaSlerpChain` **до** наложения нижней походки;
   - накладывает анимированный `gaitFrame` по `lowerMask` (защищая `gaitsequence == 0`);
   - строит матрицы только для `activeBones` и точный мировой AABB всех хитбоксов.
3. **`SV_SpartaStudioHulls` (кэш плоскостей на команду):**
   - перехватывает вызов в `SV_HullForStudioModel` для `FL_CLIENT`, оставляя `R_StudioHull` и `studio_rehlds.h` полностью нетронутыми;
   - строит и кэширует упакованные плоскости (корректно пропуская щит `i == 20 && group == 8` без потери последнего хитбокса на нестандартных моделях) и при повторных трассировках (дробь, прострелы, очереди) возвращает готовые `hull_t*` за одно 84-байтовое копирование `hitgroups`.

## 3. Защита Linux i386 ELF

Компоновщик LLD с дефолтным `--rosegment` при окончании `.rodata` в пределах 15 байт от границы страницы может создать 4 КБ немаппированный разрыв между `PT_LOAD[R]` и `PT_LOAD[RX]`. Линейный сканер сигнатур AMX Mod X при чтении сегментов `engine_i486.so` падает с `SIGSEGV` на таком разрыве. В `build_linux.py` встроен верификатор `pt_load_gaps()`, автоматически добавляющий 64-байтовый `.rodata` guard-объект (`__attribute__((used, retain, aligned(16)))`) и останавливающий сборку ошибкой при любом остаточном разрыве.
