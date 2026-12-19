# v14 — меню CleverLite + один самодостаточный exe

## Что изменилось

- `BuildTag()` → `"v14"` (`src/log.hpp`).
- Меню переписано под GUI из `projects\SRC-BASE\menus-imgui\projects\cleverlitemenu.zip`
  (адаптация `cleverlitemenu\menu.cpp` + `widgets.hpp`, без чужой копии ImGui):
  - `src/menu.hpp` — интерфейс `we::menu::ApplyStyle()` / `we::menu::Render(w, h, visible)`.
  - `src/menu.cpp` — тёмное окно 720×500, зелёный акцент, шапка с вкладками
    «Аимбот / Визуал / Инфо / Клавиши», сайдбар, карточки и виджеты на `ImDrawList`
    (чекбоксы, слайдеры, строки значений, клавиши, разделители).
  - Все настройки привязаны к `g_esp` (`esp`, `teamCheck`, `box`, `hp`, `name`, `dist`,
    `maxDist`, `thickness`, `minBoxH`, `silentAim`, `aimHead`, `aimFov`) и статистике
    `g_stats` / `g_aimShots` / `g_aimRedirects`.
  - В `src/hook.cpp` старые `ApplyStyle`/`DrawMenu` удалены; `InitImGui` вызывает
    `menu::ApplyStyle()`, `RenderFrame` — `menu::Render((int)td.Width, (int)td.Height, g_showMenu)`.
  - Шрифт прежний: Segoe UI 16 с `GetGlyphRangesCyrillic()`; текст меню поправлен,
    чтобы в нём не было символов вне этого диапазона (em dash заменён на `-`).
- Логика v13 (silent aim: подмена `AimPoint` в `PredictOwnShot` + `ClientSendInput`)
  и v11 (scope lens ESP) не менялась.

## Один exe (автоинжектор)

- `tools/auto_loader.cpp` + `tools/embed.rc` → `build\wareast.exe`, прод-копия
  `dist\wareast.exe` (в `dist\` теперь только этот файл).
- DLL `wareast_esp.dll` вшита ресурсом `RCDATA 101` через `windres`.
- Порядок работы `wareast.exe`:
  1. читает ресурс DLL, считает FNV-1a 64;
  2. распаковывает в `%TEMP%\wareast\v14\<fnv64>\wareast_esp.dll` (путь содержит
     `\wareast\v14\` — его видит `NeutralizeOldBuilds()`; подпапка с хешем не даёт
     `LoadLibraryW` вернуть старый уже загруженный модуль после ребилда);
  3. ищет процесс `WarEast Warfare.exe` (ждёт, если игра ещё не запущена);
  4. ждёт появления модуля `GameAssembly.dll` (до 120 с, затем инжектит как есть);
  5. `OpenProcess` → `VirtualAllocEx` + `WriteProcessMemory` (UTF-16 путь) →
     `CreateRemoteThread(LoadLibraryW)`; проверяет наличие модуля с полным путём в
     снапшоте модулей цели; повторный запуск на том же билде не инжектит копию;
  6. печатает статус по-русски (UTF-8 console), путь лога и хоткеи, выходит.
- CMake: `enable_language(RC)`, `wareast_esp` включает `src/menu.cpp`,
  `configure_file(tools/embed.rc → build/embed.rc)`, `OBJECT_DEPENDS` на
  `build/wareast_esp.dll` (чтобы windres видел DLL), цель `wareast` (OUTPUT_NAME `wareast`).

## Фикс краша при запуске вместе с игрой (19.12, 14:06)

- Симптом: запуск старого `wareast.exe` при запущенной/стартующей игре ронял игру и на вид
  инжектор. В логе 14:01:19.632–19.633 (`pid=9028`, новый exe с DLL `8daf56b0...`):
  `dll[v14]: attached ...` и сразу `game: GameAssembly=... getPos=...`, дальше тишина.
- `Application Error` 14:01:20: faulting app `WarEast Warfare.exe`, faulting module
  `wareast_esp.dll` (путь `...\wareast\v14\333431f0207afa31\wareast_esp.dll`), exception
  `0xc0000005`, fault offset `0x17a4`. Краш-события `wareast.exe` в журнале нет: инжектор
  штатно выходил после `УСПЕХ` (Sleep 1200 мс), закрытие его консоли совпало с падением игры.
- Дизасм старого DLL: `0x2037817a4: mov rdx, QWORD PTR [rbx+0x10]` в `LogClass` — чтение
  `klass->name`; `rbx` = `0x20006b95` (encoded token из слота `WEBattle`, RVA `0x1e230a0`).
  Причина: автоинжектор вливает DLL сразу при появлении `GameAssembly.dll`, до `il2cpp_init`,
  а тогда слоты метадаты ещё содержат encoded tokens (`0x20006b95`, `0x20006bf1`, `0x20006e37`,
  `0x20006ef1`, `0x20006c11`), а не `Il2CppClass*`.
- Фикс (первая итерация; гейт по всем 5 слотам позже оказался слишком строгим — см. ниже):
  - `src/game.cpp`: `ReadableRange()`, `MetadataSlotReady()`, `MetadataReady()` — проверяют все
    пять используемых слотов (`WEBattle`, `WEBrain`, `WENet`, `WESCOPE`, `WEBUILTINSCOPE`):
    слот читаем, `klass >= 0x10000`, выровнен на 8, `klass+0x10..0x20` читаемы, `name/ns`
    либо 0, либо читаемы. `InitGame()` до готовности возвращает false и один раз пишет
    `game: GameAssembly=%p loaded, waiting for IL2CPP metadata...`; `LogClass()` дополнительно
    защищён `ReadableRange` (не читает мусорные указатели).
  - `src/dllmain.cpp`: ожидание в `InitThread` увеличено 120 → 360 попыток (180 с), после
    таймаута — `GameAssembly.dll not found or IL2CPP not ready`.
  - Логика хуков/меню/aim не менялась; после готовности метадаты всё идёт тем же путём, что в v13.
- Сборка: `build.bat` — успех (14:06); новые артефакты:
  - `build\wareast_esp.dll`: 1 415 680 Б,
    sha256 `4f4c069cacf2761863a52be36475eb1b476f2af5d0d26e86b61c81349d82746d`.
  - `build\wareast.exe` = `dist\wareast.exe`: 1 646 080 Б,
    sha256 `2ea8d84585604bce180d3a1ddf08add5b8e699abd6dcf9d4d31b8244dd7e3dae`.
  - `build\wareast_loader.exe`: 40 960 Б,
    sha256 `7b24a8b3299c05d898166e6d7f6c6afed444f5640f57ce91414044a922fbb64e`.
  - RCDATA 101 в exe: 1 415 680 Б, sha256 `4f4c069c...d82746d`, побайтно равен DLL.
  - В `dist\` только `wareast.exe`.
- Проверка на dummy (`v14_dummy\run_test.py`, обновлён): dummy `GameAssembly.dll` пишет в пять
  слотов encoded tokens как в реальном неинициализированном образе, держит их 4 с, затем
  подменяет на валидные fake `Il2CppClass*`. Тест 14:06:52, PID 3024:
  - loader распаковал в `%TEMP%\wareast\v14\ed58802df07853ef\wareast_esp.dll` (FNV нового DLL),
    заинжектил, base `0x7ff924df0000`, exit 0;
  - лог: `[14:06:52.958] dll[v14]: attached ... pid=3024`,
    `[14:06:52.958] game: GameAssembly=... loaded, waiting for IL2CPP metadata...`,
    и только `[14:06:56.529] game: GameAssembly=... getPos=... | cls WEBattle ... name=WEBattle`,
    `hooks: create present=0`, `hooks: enable=0`, `coexist: old builds=0`;
  - dummy остался жив, `TEST RESULT: PASS`.
- Итог: старый путь краша (deref encoded token в `LogClass`) закрыт и проверен на dummy;
  в боевую игру live-инжект не делался (игру не запускал).
- Флешка `D:` не подключена — бэкап пропущен.

## Фикс «меню нет» после первого фикса (19.12, 14:15–14:17)

- Симптом: после сборки 14:06 (`4f4c069c...`) игра не крашится, но меню по Insert не появляется.
  Лог пользователя 14:09:28 (`pid=1864`): `dll[v14]: attached` и
  `game: GameAssembly=... loaded, waiting for IL2CPP metadata...` — дальше ни строчки, хотя игра
  работала ~2 минуты. Значит, `MetadataReady()` так и не стал true; `InstallHooks()` не вызвался.
- Пассивное чтение памяти живого процесса (PID 3052, на меню, 14:13) по пяти слотам:
  - `WEBattle` RVA `0x1e230a0` = `0x000001e721e78600` → `name='WEBattle' ns='WarEast'`
  - `WEBrain` RVA `0x1e23a78` = `0x000001e721de90c0` → `name='WEBrain' ns='WarEast'`
  - `WENet` RVA `0x1e27c88` = `0x000001e721deebf0` → `name='WENet' ns=''`
  - `WEScope` RVA `0x1e292f8` = `0x0000000020006ef1` (encoded token!)
  - `WEBuiltinScope` RVA `0x1e23d48` = `0x0000000020006c11` (encoded token!)
  IL2CPP патчит usage-слоты лениво: core-классы уже `Il2CppClass*`, а scope-классы остаются
  токенами, пока игровой код scope не выполнится впервые. Старый `MetadataReady()` требовал все
  пять → вечное ожидание, ни Present-хука, ни ImGui, ни меню.
- Фикс (`src/game.cpp`):
  - `MetadataCoreReady()` — стартовый gate только по `WEBattle`, `WEBrain`, `WENet`;
  - `StaticFields(slotRva)` перед каждым чтением проверяет `MetadataSlotReady(g_base, slotRva)`
    и возвращает 0, пока слот — токен; когда игра пропатчит scope-слоты, чтение само заработает;
  - в лог ожидания добавлены флаги `(battle=.. brain=.. net=.. scope=../..)`.
- Сборка 14:15 (`build.bat` — успех), новые артефакты:
  - `build\wareast_esp.dll`: 1 415 680 Б,
    sha256 `a6d38e4947ca49753cb0a967fa6644e082ebf51af207cbe24d1930206a54c7a2`.
  - `build\wareast.exe` = `dist\wareast.exe`: 1 646 080 Б,
    sha256 `4d40e5e7ab5041047e3f29f45a0f6ebde2b98107e1a95ccb25d72fb2b3c36957`.
  - `build\wareast_loader.exe`: 40 960 Б,
    sha256 `b27bbec99b98f9c2bd5efddacb99ae5a3ae44baaef12f4bee436639255a3add8`.
  - RCDATA 101 в exe: 1 415 680 Б, sha256 `a6d38e49...54c7a2`, побайтно равен DLL.
- Live-проверка 14:16:05 на реальном процессе игры PID 3052 (запущен оператором, на меню):
  - заинжекчен билд из `%TEMP%\wareast\v14\05c8eaf4ce84d1ca\wareast_esp.dll` (sha256
    `a6d38e49...54c7a2`), base `0x7ff8dc480000`;
  - лог: `attached` → `game: GameAssembly=... getPos=...` (scope-слоты при этом ещё токены, но
    init уже прошёл) → `cls WEBattle/WEBrain/WENet` → все 10 `hooks: create ...=0` с реальными
    `orig` → `hooks: enable=0` → `coexist: old builds=0` → `imgui: font segoeui.ttf` →
    `imgui: init hwnd=... sc=... backbuffer=1920x1080` → `tick[v14]` f=1, 240, ... 6000+
    (`menu=0`, `game=0` — Insert не нажимали, матч не начинали);
  - процесс PID 3052 жив, краша нет. Меню открывается Insert уже в этом процессе.
- Dummy-тест 14:16:52 (`v14_dummy\run_test.py`, ручной loader с явным PID 11048, чтобы не
  задеть запущенный реальный процесс): 4 с все слоты — токены; затем только 3 core-слота стали
  валидными fake `Il2CppClass*`, scope-слоты остались токенами; лог:
  `waiting for IL2CPP metadata... (battle=0 brain=0 net=0 scope=0/0)` → `getPos=...` → `cls` →
  `hooks: enable=0`; dummy жив, `TEST RESULT: PASS`.
- Флешка `D:` не подключена — бэкап пропущен.

## Проверка v14 (первичная сборка, 06:20, до фикса)

- Сборка: `build.bat` (MinGW g++ 16.2, Ninja, `-O2 -s`, статическая линковка) — успех.
- Артефакты:
  - `build\wareast_esp.dll` / `dist`-встроенная DLL: size 1 415 168,
    sha256 `8daf56b05455188ddd285dc7ac6a56cc4534c375437e9312ee05284f79c650a7`.
  - `build\wareast.exe` = `dist\wareast.exe`: size 1 645 568,
    sha256 `fe9dd893de7bc295cf853eb7bf018a2cfda1d71f697b7e5c96af2a612de8198e`.
  - `build\wareast_loader.exe`: size 40 960,
    sha256 `a083afe6d42800b87313b0e88507c93dd6636a807c1f3c0e0ce99844af81d884`.
- Ресурс проверен через `LoadLibraryExW(LOAD_LIBRARY_AS_DATAFILE)` + `FindResourceW`:
  RCDATA 101 = 1 415 168 байт, sha256 `8daf56b0...c650a7`, побайтно равен DLL.
- Сквозной тест автоинжектора на безопасном dummy-процессе
  (`%TEMP%\opencode\v14_dummy\WarEast Warfare.exe` PID 11200 + dummy `GameAssembly.dll`
  с .bss на 40 МБ, 06:20:29): loader нашёл процесс, распаковал DLL в
  `%TEMP%\wareast\v14\333431f0207afa31\wareast_esp.dll`, заинжектил (base `0x7ffaf8560000`),
  в логе `dll[v14]: attached ... pid=11200`, `game: GameAssembly=...`, `hooks: create
  present=0`, `hooks: enable=0`, `coexist: old builds=0 esp-disabled=0 aim-disabled=0`.
  Dummy-процесс после инжекта оставался жив; завершён тестом.
- Боевой процесс игры во время теста уже не работал (последняя запись `tick[v13]`
  в логе — 06:07:57, процесс завершился), поэтому live-инжект в игру не выполнялся;
  при следующем запуске игры достаточно запустить `dist\wareast.exe`.
- Флешка `D:` не подключена — бэкап пропущен.
