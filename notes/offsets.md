# WarEast Warfare — offsets / RVAs (клиент v4.8.559, x64, Unity IL2CPP)

База всех RVA — `GameAssembly.dll`. Пайплайн: Il2CppDumper (`script.json`/`dump.cs` в
`C:\Users\dolbo\AppData\Local\Temp\opencode\wareast\dump\`), сверка IDA, live-чтение памяти.

## Скриптовые метаданные (слоты в GameAssembly, RVA)

| Метод/класс | RVA | Примечание |
|---|---|---|
| `WEBattle` TypeInfo | `0x1E230A0` | RVA_WEBATTLE_TI |
| `WEBrain` TypeInfo | `0x1E23A78` | RVA_WEBRAIN_TI |
| `WENet` TypeInfo | `0x1E27C88` | RVA_WENET_TI |
| `Rigidbody.get_position_Injected` | `0x15E1290` | ABI: `void fn(Vec3* ret rcx, void* rb rdx)` |
| `Camera.WorldToScreenPoint_Injected` | `0x154AC80` | ABI: `void fn(Vec3* ret rcx, void* cam rdx, const Vec3* world r8)`; внутри eye=2. **Не использовать** (Y/Z врут) |
| `Camera.get_worldToCameraMatrix_Injected` | `0x154B670` | ABI: `void fn(void* cam rcx, float* out64 rdx)`; тонкая обёртка (icall ~`0x18A7880`) |
| `Camera.get_projectionMatrix_Injected` | `0x154B460` | ABI: `void fn(void* cam rcx, float* out64 rdx)`; icall ~`0x18A78D0` |
| `Camera.get_fieldOfView` | `0x154B250` | ABI: `float fn(void* cam rcx)` → xmm0; icall ~`0x18A6E68` (для лога/отладки) |

## Il2CppClass / контейнеры

| Поле | Offset |
|---|---|
| `Klass.name` (char*) | `0x10` |
| `Klass.static_fields` | `0xB8` |
| `List<T>.items` | `0x10` |
| `List<T>.size` | `0x18` |
| `T[].length` | `0x18` |
| `T[].items` (data) | `0x20` |
| `System.String.length` | `0x10` |
| `System.String.chars` (UTF-16) | `0x14` |

## Классы/поля

| Класс | Поле | Offset |
|---|---|---|
| `WEBattle` (static) | Instance | `0x10` |
| `WEBattle` | Mode (int) | `0x90` |
| `WEBattle` | Possessed (`WEBrain*`/bool-указатель) | `0x98` |
| `WEBattle` | View / Camera | `0xA8` |
| `WEBattle` | Eyes (Vec3) | `0xE4` |
| `WEBrain` (static) | All (`List<WEBrain>`) | `0x08` |
| `WEBrain` | Team (int) | `0x88` |
| `WEBrain` | playerControlled (bool) | `0x114` |
| `WEBrain` | Body (`WESoldierBody*`) | `0x1F0` |
| `WEBrain` | Mode (int; 5 = Dead) | `0x3A4` |
| `WENet` (static) | Players (`List<WEPlayer>`) | `0xC0` |
| `WENet` (static) | MyId (int) | `0xC8` |
| `WEPlayer` | id (int) | `0x10` |
| `WEPlayer` | name (`Il2CppString*`) | `0x18` |
| `WEPlayer` | team (int) | `0x20` |
| `WEPlayer` | soldier (ptr) | `0x90` |
| `WESoldierBody` | Skeleton (`WESkeleton*`) | `0x20` |
| `WESoldierBody` | HP (float) | `0x28` |
| `WESoldierBody` | Downed (bool/byte) | `0x40C` |
| `WESkeleton` | Pelvis (`WEBone*`) | `0x28` |
| `WESkeleton` | Chest (`WEBone*`) | `0x30` (v9: `Entity::chest`, aim point when `aimHead=false`) |
| `WESkeleton` | Head (`WEBone*`) | `0x38` |
| `WESkeleton` | UpperArms (`WEBone[]`) | `0x48` |
| `WESkeleton` | Forearms (`WEBone[]`) | `0x50` |
| `WESkeleton` | Hands (`WEBone[]`) | `0x58` |
| `WESkeleton` | Thighs (`WEBone[]`) | `0x60` |
| `WESkeleton` | Shins (`WEBone[]`) | `0x68` |
| `WESkeleton` | Feet (`WEBone[]`) | `0x70` |
| `WESkeleton` | Dead (bool, backing field) | `0x7C` |
| `WESkeleton` | Animated (bool) | `0x7D` |
| `WESkeleton` | AnimVelocity (Vec3) | `0x80` |
| `WEBone` | Rigidbody (`Rigidbody*`) | `0x28` |

## Silent aim / anti-cheat (v9)

Подробный разбор — `notes\silent_aim.md`. Ключевые RVA:

| Метод | RVA | ABI / заметки |
|---|---|---|
| `WEBrain.Shoot` | `0x871D40` | `void (WEBrain* this rcx, Vector3* aimPoint rdx)`; хук v9 (MinHook) |
| `WEGun.get_Muzzle` | `0x8B8DE0` | `Vector3 (WEGun* rcx)`; точка ствола |
| `WEGun.get_SightLine` / `get_Bore` | `0x8B9A00` / `0x8B8400` | ось оружия; `angle(axis, dir) > 60°` → выстрела нет |
| `WEWeapons.Shot` | `0x8245C0` | `(WESoldierBody* shooter, Vector3 muzzle, Vector3 dir, WEWeaponDef*, bool tracer, Vector3 inherit)` |
| `WENet.ShotFired` | `0x647BC0` | `(WEBrain* b)` |
| `WEAntiCheat.Fired` | `0x9DDBB0` | `(WEBrain* b, Vector3 from, Vector3 dir)`; пишет `Shot` 28 Б в `shots[b]` (до 40) |
| `WEAntiCheat.Flag` | `0x9DDE90` | `(WEPlayer* p, string msg, int amount, int)`; сумма ≥ 14 → `WEAdmin.CheatKick(p, "Anti-cheat: "+msg, 30, 0)` |
| `WEAntiCheat.ClaimOk` | `0x9DCB40` | проверка claim: угол до `Shot.dir` ≤ `max(3°, atan(|pelvisVel|*0.4+1.2)*57.3°)`, затем `Clear`/`Seen` |
| `WEAntiCheat.Clear` | `0x9DD610` | `bool (Vector3 a, Vector3 b, WESkeleton* target)` |
| `WEAntiCheat.Seen` | `0x9DF100` | `bool (WEBrain* victim, Shot* s, Vector3 at, WESkeleton* sk)`; trail-точки (до 16) + `Clear` |
| `WEBrain.get_Here` | `0x878760` | позиция для лога claim |
| `WENet.TryClaim` | `0x64BFF0` | вызывает `ClaimOk` в `0x64CB46` |
| `WENet.get_Active` | `0x653760` | гейт `WEAntiCheat.Fired` в `Shoot` |

`WEAntiCheat` static: `Enabled +0x00`, `shots +0x08`, `score +0x10`, `trails +0x20`.
`WEAntiCheat.Shot`: `time +0`, `from +4`, `dir +0x10` (28 Б).
Тексты Flag: `"touche sans tir"` (2), `"touche hors de la ligne de tir sur <name>"` (2),
`"touche à travers un mur sur <name>"` (1).
`EspSettings` v9 (дописано в конец, префикс v8 не изменён):
`+20 bool silentAim`, `+21 bool aimHead`, `+22 pad[2]`, `+24 float aimFov` (дефолт 12°, клип 1..45 в UI / 50 в коде).
Горячие клавиши v9: Insert — меню, F1 — ESP, F2 — тимчек, **F3 — silent aim**.
`tick[v9]` хвост: `| aim on=%d shots=%ld redir=%ld cands=%d best=%.1f`.

## Логика

- Позиция кости = `Rigidbody.get_position_Injected(rb = *(bone+0x28))`.
- `localTeam` = `*(possessed+0x88)`; fallback `MyId → Players[i].id → Players[i].team`.
- Цель враг, если `team != localTeam` (при `teamCheck`); себя пропускаем по `brain == possessed`.
- `dist` = евклид `|headWorld - camPos|`; `camPos = -R^T * t` из view-матрицы.
- Проекция (column-major):
  ```
  v = V * [x,y,z,1]
  clip = P * v
  ndc = clip.xy / clip.w
  sx = (ndc.x*0.5 + 0.5) * W
  sy = (0.5 - ndc.y*0.5) * H
  впереди: v.z < 0  (forwardDepth = -v.z > 0.05)
  ```
- Бокс: `top = project(head + (0,0.12,0))`, `bot = project(avg(Feet) - (0,0.04,0))`;
  X-размах по `head/foot/UpperArms[widest pair]`; высота h = bot-top; если h < minBoxH —
  расширяем вокруг середины; ширина ≥ max(6, 0.62*minBoxH).
- Цвета: враг `(255,70,70)`, союзник `(90,230,130)`.

## Исторические наблюдения (для отладки)

- В матче до рестарта: `WENet.MyId=2706`, `WEBattle.View`/камера менялись между матчами
  (проверять живой указатель `battle+0xA8`, не кэшировать).
- `WorldToScreenPoint` (eye=2): X совпадает с матричной проекцией, Y/Z — нет
  (напр. голова (523.40,28.82,-448.20) при камере (-233.3,29.6,177.2): W2S y=643.64 z=-919,
  матричная проекция y=440, forwardDepth=-920 → цель позади; на ближнем союзнике
  (862,23,-863) W2S z=-217..-293 при экранном x≈832..950).
- `filt skelDead` ≈ 16 — это неактивные/мёртвые скелеты ботов; живые боты имеют `Dead=0`.
- Позиции ботов на спавне: world ~(15..70, 27..30, −422..−455) и ~(500..530, 27..45, −430..−460);
  высота скелета ~1.6–1.8 м, ноги на y≈27.0–27.8, голова y≈28.6–29.5 (плюс боты с y=40–45 —
  вероятно на технике/возвышенности или аномальные позы).
- `Rigidbody.get_position` вызывается и для своих костей: `eyes.y≈29.7`, pelvis≈29.0 → selfDelta ~0.7.
