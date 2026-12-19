# WarEast Warfare — internal ESP + silent aim (v14)

Internal-чит для **WarEast Warfare** (Unity IL2CPP x64, Windows, DirectX 11, сборка клиента **v4.8.559**).

Один самодостаточный exe: внутри в RCDATA 101 вшита `wareast_esp.dll`, exe сам находит `WarEast Warfare.exe`, дожидается `GameAssembly.dll`, распаковывает DLL в `%TEMP%\wareast\v14\<fnv64>\wareast_esp.dll` и инжектит её через `CreateRemoteThread(LoadLibraryW)`.

Готовый билд: `dist\wareast.exe` или [Releases → v14](https://github.com/dolboebzxc000-gif/WarEast/releases/tag/v14) (там же `wareast_esp.dll` и `wareast_loader.exe`).

---

## Возможности

### Меню (CleverLite, ImGui)

- Тёмное окно 720×500, зелёный акцент, вкладки **Аимбот / Визуал / Инфо / Клавиши**.
- Кастомные виджеты на `ImDrawList` (чекбоксы, слайдеры, строки значений, клавиши).
- Рисуется в `Present`-хуке игры, курсор мыши включается только при открытом меню.

### Silent aim

- Камера и ввод игрока не трогаются: подменяется только точка прицела на пути выстрела.
- Хуки `PredictOwnShot` (`GameAssembly+0x63C330`) и `ClientSendInput` (`GameAssembly+0x61DC20`): пока у possessed-игрока стоит флаг `Fire` (`WEBrain+0x133`), 12 байт `AimPoint` (`+0x124..+0x12F`) временно заменяются на точку врага, вызывается оригинал, затем байты возвращаются как были.
- Дополнительно перехватываются `WEBrain.Shoot` (`0x871D40`), `FireRocket` (`0x864160`) и `PullTrigger` (`0x86F0C0`) — пули, ракеты и триггер идут в ту же цель.
- Выбор цели: враги (`team != localTeam`), живые, не self; угол между исходным направлением и направлением на цель ≤ `aimFov`; берётся минимальный угол.
- Точка цели: кость головы (`WESkeleton+0x38`, без +0.12) или грудь (`WESkeleton+0x30`).
- Кэш до 32 ближайших целей обновляется каждый кадр, доступ под `SRWLOCK`.

### ESP

- Бокс по скелету: верх = голова, низ = ступни, ширина по размаху головы/ног/верхних частей рук; мелкие боксы раздуваются до `minBoxH`.
- Чёрная обводка + цветной бокс + угловые скобки, HP-полоса, имя (`BOT`/`PLAYER`/ник), дистанция в метрах.
- Тимчек: свои не рисуются (свои — зелёные, если тимчек выключен).
- **Scope lens (ADS)**: если игрок в оптике, цели внутри круглой линзы прицела проецируются scope-камерой (`WEScope`) и рисуются с обрезкой по bbox линзы; остальные — обычной проекцией main-камеры.
- Проекция считается вручную по `worldToCameraMatrix` и `projectionMatrix` (column-major); `Camera.WorldToScreenPoint` не используется (врёт по Y/Z).

### Загрузчик

- Ждёт процесс игры (можно запустить `wareast.exe` до игры), затем до 120 с ждёт `GameAssembly.dll` в процессе.
- Ранний инжект безопасен: DLL не читает слоты метадаты, пока IL2CPP не заменит encoded tokens (`0x20006b95` и т.п.) на `Il2CppClass*`. Ждёт до 180 с готовности core-слотов (`WEBattle`, `WEBrain`, `WENet`); `WEScope`/`WEBuiltinScope` проверяются лениво на каждом чтении, потому что игра патчит их только при первом заходе в scope-код.
- Повторный запуск того же билда видит уже загруженный модуль и не инжектит копию; после ребилда хеш-подпапка `%TEMP%\wareast\v14\<fnv64>\` не даёт `LoadLibraryW` вернуть старую DLL.
- Лог: `%TEMP%\wareast_esp.log` (append-only).

---

## Клавиши

| Клавиша | Действие |
|---|---|
| **Insert** | открыть / закрыть меню |
| **F1** | ESP вкл/выкл |
| **F2** | тимчек вкл/выкл |
| **F3** | silent aim вкл/выкл |

## Настройки по умолчанию

| Параметр | По умолчанию | Диапазон / примечание |
|---|---|---|
| `esp` | `true` | F1 |
| `teamCheck` | `true` | F2, скрыть своих |
| `box`, `hp`, `name`, `dist` | `true` | отрисовка элементов ESP |
| `maxDist` | `3000` м | слайдер 50..3000 |
| `thickness` | `2.0` px | слайдер 1..4 |
| `minBoxH` | `12` px | слайдер 0..30 |
| `silentAim` | `true` | F3 |
| `aimHead` | `true` | выкл = грудь |
| `aimFov` | `12°` | слайдер 1..45°, жёсткий клип в коде 50° |

---

## Запуск

1. Запусти **WarEast Warfare** (или сначала `wareast.exe` — он подождёт игру).
2. Запусти `dist\wareast.exe`. Если игра запущена от администратора — запускай exe тоже от администратора.
3. В игре нажми **Insert** — откроется меню.

Статус пишется в консоль загрузчика и в `%TEMP%\wareast_esp.log`. В логе нормального старта должны быть:

```
dll[v14]: attached base=... pid=...
game: GameAssembly=... getPos=... w2s=... viewMat=... projMat=... fov=...
cls WEBattle: klass=... ns=WarEast name=WEBattle
hooks: create present=0 ...
hooks: create shoot=0 ... pred=0 ... send=0 ...
hooks: enable=0
imgui: init hwnd=... backbuffer=1920x1080
tick[v14]: f=1 ...
```

При первом запуске на меню/в бою может быть строка `waiting for IL2CPP metadata...` — это ожидание, пока IL2CPP пропатчит core-слоты.

Ручной вариант инжекта (для отладки):

```bat
build\wareast_loader.exe <pid> <path-to-wareast_esp.dll>
```

## Сборка

Нужны MinGW-w64 (gcc/g++, windres), CMake ≥ 3.20, Ninja.

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_C_COMPILER="C:/path/to/mingw64/bin/gcc.exe" ^
  -DCMAKE_CXX_COMPILER="C:/path/to/mingw64/bin/g++.exe"
cmake --build build
```

Или `build.bat` (в репозитории он настроен под пути машины, где собирался релиз).

Артефакты:

- `build\wareast_esp.dll` — внутренняя DLL (MinHook + ImGui + D3D11);
- `build\wareast_loader.exe` — простой инжектор по PID;
- `build\wareast.exe` — самодостаточный exe с вшитой DLL (RCDATA 101);
- `dist\wareast.exe` — релизный бинарник.

Зависимости лежат в `third_party\`: ImGui (docking-ветка 1.93.1 WIP) и MinHook.

## Структура репозитория

```
src/
  dllmain.cpp      точка входа DLL, поток инициализации
  game.cpp/.hpp    чтение IL2CPP-метадаты, снапшот мира, проекция, scope
  esp.cpp/.hpp     ESP, кэш целей, отрисовка в ImGui
  hook.cpp/.hpp    Present/ResizeBuffers, хуки игры, silent aim, меню, хоткеи
  menu.cpp/.hpp    CleverLite-меню на ImDrawList
  log.hpp          BuildTag() = v14, лог
tools/
  auto_loader.cpp  standalone-загрузчик (ищет игру, распаковывает RCDATA 101, инжектит)
  loader.cpp       ручной инжектор по PID
  embed.rc         RCDATA 101 -> wareast_esp.dll
notes/
  offsets.md       RVA/офсеты клиента v4.8.559, логика проекции
  silent_aim.md    разбор стрельбы и анти-чита WEAntiCheat
  v14_menu_loader.md  история v14: фикс краша инжекта и ленивых scope-слотов
dist/
  wareast.exe      готовый билд v14
third_party/
  imgui/           ImGui 1.93.1 WIP + backends win32/dx11
  minhook/         MinHook 1.3.4
```

## Технические заметки

- **Только чтения в Present**: никаких managed-вызовов IL2CPP из `RenderFrame` (дедлок рантайма). Разрешены сырые чтения памяти и тонкие нативные icall-обёртки (`Rigidbody.get_position_Injected`, `Camera.*_Injected`, `Component.get_transform`, `Transform.get_localToWorldMatrix_Injected`).
- **Silent aim вне Present**: хуки MinHook на игровых функциях, там же обновляется кэш целей.
- **Слоты метадаты**: `WEBattle` (`0x1E230A0`), `WEBrain` (`0x1E23A78`), `WENet` (`0x1E27C88`) — core; `WEScope` (`0x1E292F8`) и `WEBuiltinScope` (`0x1E23D48`) игра патчит лениво. Любое чтение слотов идёт через `StaticFields()` с проверкой `MetadataSlotReady()`.
- **RVA привязаны к клиенту v4.8.559.** После обновления игры их придётся переснять — список и методика в `notes\offsets.md`.

## Ограничения

- Только Windows x64 + WarEast Warfare v4.8.559 (клиент игры должен быть DX11).
- Анти-чит игры (`WEAntiCheat`) проверяет `Sanitize`, `ClaimOk`, `Clear/Seen`; редирект `AimPoint` делает запись `Fired` согласованной с пулей. Но это не гарантия вечной недетектности: после обновлений клиента поведение анти-чита может измениться.
- Для инжекта в игру, запущенную от администратора, нужны права администратора.

## Лицензия

MIT. См. `LICENSE`.
