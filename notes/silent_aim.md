# WarEast Warfare — silent aim (v9): разбор хука и анти-чита

Клиент v4.8.559, x64, Unity IL2CPP. Все RVA — от базы `GameAssembly.dll`.
Бинарь/дамп: `%TEMP%\opencode\wareast\GameAssembly.dll`, `dump\script.json` (Il2CppDumper).
Дизасмы: `%TEMP%\opencode\wareast\dis_shoot.txt`, `dis_anticheat_fired.txt`,
`dis_claimok_full.txt`, `dis_flag_full.txt`, `dis_seen.txt`, `dis_clear_full2.txt`,
`dis_tryclaim.txt`, `dis_antcheat*.txt`.

## 1. Точка хука: `WEBrain.Shoot` (RVA `0x871D40`)

ABI (Win64): `void WEBrain__Shoot(WEBrain_o* this /*rcx*/, Vector3_o* aimPoint /*rdx*/, const MethodInfo*)`.
В дизасме: `rdi = rcx = this`, `rbx = rdx = aimPoint` (указатель на 12-байтный `{x,y,z}`).

Почему именно `Shoot` — это единственный источник направления выстрела локального игрока:

1. `this+0x1F0` = `WESoldierBody*`; `[body+0xC8]` = текущий `WEGun*`; `WEGun.get_Def()` (`0x8B8450`).
   Если `get_Launcher()` (`0x8B8C80`) != 0 → ветка `FireRocket` (`0x864160`, `0x8739D0`) — ракеты
   НЕ идут через основной расчёт ниже (silent aim их не трогает).
2. `get_Muzzle` (`0x8B8DE0`) → точка ствола; `diff = *aimPoint − muzzle`;
   `len = |diff|` (`0x2BE260`, норма вектора), `dir = diff / max(len, 0.01)` (`0x1838B28 = 0.01`).
3. Ось оружия: если `[this+0x114]` (playerControlled) && `[this+0x132]` && `[this+0x137]` →
   `WEGun.get_SightLine` (`0x8B9A00`), иначе `WEGun.get_Bore` (`0x8B8400`).
   `angle(axis, dir)` (`0x2BD7F0`); **если > 60° (`0x1838C24`) → выход без выстрела** (`0x87250E`).
   Это жёсткий лимит: цель silent aim должна быть ближе 60° к оси оружия (в v9 FOV режется 50°,
   дефолт 12°).
4. Дальше: `Random.insideUnitCircle` / `Random.Range`, разброс по `def+0x70`,
   `MuzzleBlocked` (`0x869570`) ×3, `FriendInLine` (`0x865CF0`), `Physics.Raycast` и т.п.
   Собранный `dir` (с разбросом) уходит в:
   - `WENet.ShotFired` (`0x647BC0`, вызов `0x8730D3`),
   - `WEAntiCheat.Fired` (`0x9DDBB0`, вызов `0x873181`, только если `WENet.get_Active()` и `WENet static+0x14 != 0`),
   - `WEWeapons.Shot` (`0x8245C0`, вызов `0x873281`): `(WESoldierBody* shooter, &muzzle, &dir, WEWeaponDef*, tracer, inherit)`
     — хитскан/пуля,
   - `WECombat.Report` (`0x898DA0`), `WEGun.Fired` (`0x8B1640`), гильзы/дым/вспышка, запись
     `[this+0x3B8] = Time.time`, `[this+0x2A4] = Time.time + interval/range`, burst (`+0x2B0`),
     `Reload` (`0x86F5B0`) при `Rounds == 0`.

Т.е. подмена `aimPoint` на входе синхронно меняет пулю, репорт и запись `WEAntiCheat.Fired`.
Камера и `WEInput.AimPoint` не трогаются.

## 2. Анти-чит: что реально проверяется

Статика `WEAntiCheat`: `Enabled@+0x00`, `shots@+0x08` (`Dictionary<WEBrain, List<Shot>>`),
`score@+0x10` (`Dictionary<string, List<KeyValuePair<float,int>>>`), `trails@+0x20`.

### 2.1 `WEAntiCheat.Sanitize` (`0x9DECF0`)
Проверяет только `WEInput`: конечность/диапазоны/скорость `Move/AimPoint/Throttle/Steer`.
Направление выстрела/аим не валидирует. При невалиде `Flag(p, msg, 1, 0)` (вызовы из Sanitize:
`0x9DEF8B`, `0x9DF03F`, `0x9DF095`).

### 2.2 `WEAntiCheat.Fired(WEBrain* b, Vector3 from, Vector3 dir)` (`0x9DDBB0`)
Без проверки `Enabled`. В `shots[b]` добавляет `Shot` (28 байт):
`float time@+0`, `Vector3 from@+4`, `Vector3 dir@+0x10`. Список тримится до 40 последних (`0x28`).
С учётом того, что `Shoot` зовёт `Fired` с уже подменённым `dir`, запись консистентна с пулей.

### 2.3 `WEAntiCheat.Flag(WEPlayer* p, string msg, int amount, int)` (`0x9DDE90`)
Ключ: `"p:"+[p+0x80]` иначе `"d:"+[p+0x70]` иначе `"n:"+[p+0x18]`.
Чистит старые записи, добавляет `(Time.time, amount)`, суммирует.
Debug.Log `[WE] anti-triche : <key> (<p+0x18>) : <sum> (<amount>)`.
**Сумма ≥ 14 (`cmp [rsp+0x20], 0xe`) → `WEAdmin.CheatKick(p, "Anti-cheat: " + msg, 30, 0)`**
(`0x7D59B0`; 30/0x1e — параметр кика, детально не разбирался).

### 2.4 `WEAntiCheat.ClaimOk(p, shooter, victim, zone, Vector3* at, float window)` (`0x9DCB40`)
- `Enabled == 0` (static+0xb8 -> [+0]) → true.
- Нет `shots[shooter]` → `Flag(p, "touche sans tir", 2)` → false.
- Идёт по выстрелам от новых к старым; если `Time.time − shot.time > window` → break.
  `v = at − shot.from`; если `|v| < 0.05` (`0x1838DBC`) → true.
  Допуск угла: `max(3°, atan(|pelvisVel| * 0.4 + 1.2) * 57.2958°)`
  (`0x1838B60=0.4`, `0x1838DFC=1.2`, `0x1838BB8=3`, `0x1839094=57.2958`).
  Считает `angle(shot.dir, v)` (`0x2BD7F0`), копит минимум (старт 180°, `0x183909C`).
- Если угол ≤ допуска (`visited=1`):
  1) `Clear(shot.from, at, skel)` (`0x9DD610`) → true;
  2) `Clear(shot.from, at − pelvisVel*0.3, skel)` (`0x1838B4C=0.3`) → true;
  3) `Seen(victim, shot, at, skel)` (`0x9DF100`) → true;
     (`Seen` ищет в `trails[victim]` (static+0x20, кольцевой буфер 16 записей) свежую точку
      не старше `0x1838B80` сек и проверяет `Clear` от неё к `at`.)
  4) если `|headBone − at|² < 4.0` (`0x1838BC0=4`, радиус 2 м): `Clear(shot.from, at + staticVec*0.08, skel)`
     (`0x1838FF4=0.08`) → true;
  иначе идёт к предыдущему выстрелу.
- После цикла:
  - `visited == 0`: если min-угол ≤ 45° (`0x1839090`) → тихий false; иначе
    `Flag(p, "touche hors de la ligne de tir sur <victim.name>", 2)` → false;
  - `visited == 1`: (опц. лог WENet static+0x79 `"[WE] touche refusée : ..."`) →
    `Flag(p, "touche à travers un mur sur <victim.name>", 1)` → false.
- `TryClaim` (`0x64BFF0`) вызывает `ClaimOk` в `0x64CB46`; `at` — точка попадания (из claim),
  `window` — `xmm7` (float на стеке `[rsp+0x28]`), `zone` — `r9` (используется только в логе).

Итог: при silent aim пуля, `Shot.dir` и точка попадания геометрически согласованы (угол ≈ 0),
а `Clear(shot.from, at)` для видимой цели истинно → `ClaimOk` возвращает true, `Flag` не растёт.
`Flag` возможен только если стрелять в цель, которой не видно из ствола (за укрытием), но тогда
и пуля обычно упирается в укрытие и claim не возникает.

## 3. Реализация v9 (`src/hook.cpp`, `src/esp.cpp`, `src/game.cpp`)

- MinHook на `GameAssembly+0x871D40` (`hkShoot`), создаётся в `InstallHooks()` до
  `MH_EnableHook(MH_ALL_HOOKS)`: лог `hooks: create shoot=0 target=... orig=...`.
- В детуре:
  - если `!g_esp.silentAim` / нет указателей → оригинал без изменений;
  - `CurrentPossessed() != self` → это бот, пропуск (редирект только для possessed-игрока);
  - читаем `orig = *aimPoint`, проверяем конечность/диапазон;
  - `PickAimTarget(self, orig, pt, brain, ang)` — берёт кандидата из кэша рендер-потока;
  - если найден: `g_origShoot(self, &pt)` (своя копия на стеке, `*aimPoint` в памяти игры не портим),
    инкремент `g_aimRedirects`, лог `aim[fire #n]: ...` (первые 24 и каждая 200-я);
  - иначе `g_origShoot(self, aimPoint)`.
- Кэш целей (`RenderEsp` → `UpdateAimCache`, каждый кадр даже при выключенном ESP):
  - враги из `WorldSnapshot` (`team != localTeam`, живые, не downed, не Dead, скелет жив);
  - точка: `aimHead=true` → `Entity::headRaw` (кость головы без +0.12), иначе `Entity::chest`
    (кость `WESkeleton+0x30`, добавлена в `Snapshot`), фоллбэк — `head`;
  - `AimCache{possessed, battle, camPos, camFwd, count, AimTarget[32]}` под `SRWLOCK`
    (рендер пишет exclusive, `Shoot` читает shared); максимум 32 ближайших.
- Выбор в `PickAimTarget`: направление = `normalize(origAim − camPos)` (куда реально целится игрок;
  если < 0.25 м — `camFwd`); угол до цели; фильтр `angle ≤ aimFov` (клип 0.5..50°, дефолт 12°);
  минимальный угол; `BrainAlive(brain)` (повторная проверка hp/downed/mode/skeldDead).
- `EspSettings` (v9 дописал поля в конец, префикс v8 не тронут):
  `+20 bool silentAim=false`, `+21 bool aimHead=true`, `+22 pad[2]`, `+24 float aimFov=12.0f`.
  `FindEspSettings` старого билда читает только `+0..+15`, так что `NeutralizeOldBuilds` работает.
- Меню: чекбоксы «Silent aim: пули в цель [F3]», «Целиться в голову (выкл = грудь)»,
  слайдер «Silent aim FOV, °» (1..45). Горячая клавиша **F3** — вкл/выкл silent aim.
- `tick[v9]` дополнен: `| aim on=%d shots=%ld redir=%ld cands=%d best=%.1f`
  (`shots` — вызовы `Shoot` possessed-игрока при включённом silent aim; `redir` — подмены;
  `cands/best` — число врагов в кэше и минимальный угол к камере для отладки).
- Счётчики: `volatile long g_aimShots, g_aimRedirects` (`esp.cpp`).

## 4. Что проверять в бою

1. `tick[v9] ... aim on=1 ... cands>0` — кэш видит врагов.
2. Выстрел в сторону врага в пределах FOV (или наведение на врага): в логе
   `aim[fire #...]: orig=(...) -> brain=... pt=(...) ang=...` и рост `redir`/`shots`.
3. В `%LOCALAPPDATA%\..\LocalLow\...\Player.log` / Debug.Log нет `[WE] anti-triche` с
   `touche ...` и нет кика (`CheatKick`), счёт `Flag` не растёт.
4. Ракетницы/лончеры (`get_Launcher != 0`) не редиректятся — ветка `FireRocket` до нашего расчёта.
5. Ограничения: угол к оси оружия (SightLine/Bore) > 60° — оригинал молча выходит (наша цель
   должна быть в FOV, дефолт 12°); прицеливание в голову может не попасть в мелкую кость на
   большой дистанции из-за разброса — тогда переключить на грудь.
