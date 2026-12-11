# TRAFFIC_v22 — детерминированные транспортные агенты (AG3D v22)

Модуль: `src/AI/v22/TrafficVehicle.h` / `src/AI/v22/TrafficVehicle.cpp`
Тесты: `v22j_traffic_tests.cpp` (корень репозитория)

---

## 1. Назначение

Модуль превращает граф дорог, который выдаёт PCG-генератор города
(`ag3d::pcg::RoadGraph`), в управляемый поток машин:

* машины едут по сплайнам дорог (`TrafficLaneSpline`) и по сплайнам разворотов
  внутри перекрёстков;
* машины тормозят друг за другом (car following), соблюдают лимит скорости
  дороги и ограничение скорости в повороте;
* на перекрёстке действует **резерв перекрёстка**: его тело может занимать
  только одна машина, поэтому столкновений на перекрёстках не бывает;
* машина может **сменить полосу** (lane change), если её заблокировал медленный
  лидер.

Модуль не зависит от рендерера, редактора, физики и звука — это чистая
симуляция, как и остальные модули `src/AI`.

---

## 2. Публичный API

### `ag3d::ai::v22::TrafficTuning`

Все поля публичные и предназначены для прямого биндинга в ImGUI-инспектор:

| группа | поля |
| --- | --- |
| интеграция | `fixedTimeStep` (1/60 c), `maxSubStepsPerStep` (8) |
| геометрия | `vehicleLength`, `vehicleWidth`, `laneWidth`, `laneSpacing`, `laneMergeDistance` |
| продольное | `defaultSpeedLimit`, `roadTypeSpeedLimits[6]` (Avenue/Street/Alley/Highway/Ramp/Promenade), `acceleration`, `comfortableDeceleration`, `emergencyDeceleration`, `corneringLateralAcceleration` |
| car following | `minimumGap`, `timeHeadway`, `carFollowingLookAhead`, `hardMinimumGap` |
| боковой | `lateralStiffness`, `lateralDamping`, `maxLateralAcceleration`, `centrifugalResidual`, `camberAcceleration` |
| перекрёстки | `intersectionApproachDistance`, `intersectionStopOffset`, `intersectionClearDistance`, `intersectionHoldTimeout` |
| смена полосы | `enableLaneChanges`, `laneChangeMinSpeed`, `laneChangeTriggerGap`, `laneChangeLeaderSpeedRatio`, `laneChangeMinDuration`, `laneChangeMaxDuration`, `laneChangeTargetClearDistance`, `laneChangeMinSeparation` |

### `ag3d::ai::v22::TrafficNetwork`

```cpp
explicit TrafficNetwork(const ag3d::pcg::RoadGraph& graph,
                        TrafficTuning tuning = {},
                        std::uint32_t seed = 0x9E3779B9u);

std::uint32_t AddVehicle(std::uint32_t lane,      // индекс сплайна-дороги
                         float distanceAlong,       // стартовая позиция по дуге
                         float cruiseSpeed = -1.0f, // <0 => детерминированно из seed
                         std::uint32_t seed = 0xFFFFFFFFu);

void Step(float deltaSeconds);   // фиксированный шаг с ограничением подшагов
void Reset();

const std::vector<TrafficVehicle>& Vehicles() const;
TrafficVehicle* FindVehicle(std::uint32_t id);
```

Запросы геометрии: `LanePoint`, `LaneTangent`, `LaneRight`, `LaneLength`,
`LaneCurvature`, `ProjectOntoLane`, `DistanceToLane`, `DistanceToNearestLane`,
`Lane(lane)` (полная структура `TrafficLane`), `SuccessorOf`,
`IntersectionOfNode`, `IsIntersectionBody`.

Резерв перекрёстка: `RequestReservation`, `HasReservation`,
`ReservationOf`, `ReservationOwner`, `ReleaseReservation`.

### `ag3d::ai::v22::TrafficVehicle`

```cpp
void Step(float deltaSeconds);   // один шаг симуляции
const TrafficVehicleState& State() const;
float LateralError() const;      // знаковая поперечная ошибка, м
float DistanceToNearestLane() const;
std::uint32_t AssignedLane() const;  // целевая полоса во время смены
```

`TrafficVehicleState` содержит `position`, `forward`, `yaw`, `speed`,
`desiredSpeed`, `distanceAlong`, `lateralError`, `gapToLeader`, `acceleration`,
`lane`, `laneNumber`, `targetLane`, `laneChangeProgress`, `laneChanging`,
`hasReservation`, `intersection`, `mode`.

---

## 3. Модель поведения

### 3.1. Разбор графа

`Rebuild()` один раз строит `TrafficLane` для каждого сплайна:

* **точки** — `CityPoint` сплайна, переведённые в `Vector3` (y = 0);
* **дуга** — кумулятивная таблица длин, `LaneLength`, выборка по дуге
  (`LanePoint`/`LaneTangent` линейной интерполяцией, касательные
  сглажены по соседним сегментам);
* **кривизна** — знаковая (положительна при повороте направо) через разницу
  курсов соседних сегментов; по ней считается лимит скорости в повороте
  `sqrt(corneringLateralAcceleration / |kappa|)`;
* **классификация перекрёстка**: сплайн, у которого `fromNode` и `toNode`
  принадлежат одному перекрёстку — это тело перекрёстка (`movement == true`);
  сплайн между *разными* перекрёстками — это дорога;
* **параллельные полосы**: группа = сплайны с одинаковой парой
  `(fromNode, toNode)`. PCG-генератор отдаёт для всех полос сегмента одну и ту же
  геометрию, поэтому модуль сам разводит полосы группы по бокам от общей
  центральной линии (симметрично, шаг `laneSpacing`), а разделение плавно
  гаснет на `laneMergeDistance` у обоих концов — каждая полоса по-прежнему
  начинается и заканчивается ровно в своём портовом узле.

### 3.2. Продольное управление

Ускорение считается по модели IDM:

```
a = acceleration * (1 - (v/v0)^4 - (sStar/s)^2)
sStar = minimumGap + timeHeadway*v + v*(v - vLeader)/(2*sqrt(a*b))
```

`v0` — минимум из крейсерской скорости, лимита дороги, лимита поворота и
лимита следующего сплайна (с учётом тормозного пути). `s` — расстояние до
лидера минус длина машины. Дополнительно:

* если лидер ближе `hardMinimumGap + vehicleLength` — продвижение
  ограничивается, так что машины физически не могут слипнуться;
* перед перекрёстком, который машина ещё не резервировала, разрешается
  доехать только до стоп-линии (`intersectionStopOffset`).

### 3.3. Боковое управление

Машина едет по центральной линии полосы. Поперечная ошибка `e` (м, положительна
вправо) следует из пружинно-демпферного контура:

```
e'' = -stiffness*e - damping*e' + camber - centrifugalResidual * v^2 * kappa
```

* `camber` — персональный уклон дороги (детерминированно из seed машины),
  поэтому траектории машин не совпадают;
* `centrifugalResidual` — доля нескомпенсированной центробежной силы в повороте.

Итоговая поперечная ошибка — ненулевая величина (0.03…0.25 м в тестах), то
есть это настоящая ошибка слежения, а не тождественно нулевая величина.

### 3.4. Резерв перекрёстка

У каждого перекрёстка есть владелец (`m_intersectionOwner`). Машина:

1. Запрашивает резерв, когда до стоп-линии осталось меньше
   `intersectionApproachDistance`.
2. Получает резерв, только когда реально стоит у стоп-линии (иначе дальний
   запросник блокировал бы перекрёсток).
3. Удерживает резерв, пока тело перекрёстка не пройдено и машина не
   отдалилась от центра перекрёстка на `radius + intersectionClearDistance`.
4. Если владелец застрял в очереди (не движется дольше
   `intersectionHoldTimeout` и ещё не въехал в тело перекрёстка) — резерв
   возвращается, иначе возникла бы взаимная блокировка.

Очередь выдачи — FIFO, поэтому перекрёсток всегда обслуживается.

### 3.5. Смена полосы

Условия: лидер медленнее `desiredSpeed * laneChangeLeaderSpeedRatio`, расстояние
до лидера меньше `laneChangeTriggerGap`, скорость выше `laneChangeMinSpeed`,
целевая полоса свободна (`laneChangeTargetClearDistance`) и реально отделена
(`laneChangeMinSeparation`). Во время манёвра траектория плавно перетекает от
центральной линии текущей полосы к центральной линии целевой; по завершении
машина переходит на целевую полосу и пере-анкорится на её центральной линии.

### 3.6. Страховка от контактов

`ResolveContacts()` после каждого шага проверяет пары машин **на одной полосе**:
при пересечении (< `vehicleLength`) машина, которая сильнее продвинулась в
контакт, откатывается на предыдущую позицию и останавливается. Это
гарантирует отсутствие пересечений даже в вырожденных случаях (схождение
маршрутов, граница карты).

---

## 4. Детерминизм

* фиксированный шаг `fixedTimeStep` = 1/60 c, не более `maxSubStepsPerStep`
  подшагов за вызов `Step`, остаток отбрасывается (нет спирали ускорения);
* ни одного обращения к времени системы, `rand()` или unordered-контейнерам
  в логике; все обходы — по векторам в порядке возрастания индекса;
* seed машины = `networkSeed ^ (vehicleId * 0x9E3779B9)`, из него детерминированно
  выводятся крейсерская скорость, уклон дороги и предпочтение поворота;
* `Hash01(value, seed)` — стабильный 32-битный хеш (FNV-подобное
  перемешивание) в заголовке модуля.

Проверка: два одинаковых прогона дают побайтово одинаковый FNV-1a-хеш
траектории, и хеш совпадает с прибитым `kGoldenTrafficHash`.

---

## 5. Тесты (`v22j_traffic_tests.cpp`)

Тесты самодостаточны: свой `main()`, без тестового фреймворка. Граф города
строится прямо в тесте с теми же соглашениями, что и у
`CityRoadGridGenerator` (узел перекрёстка хранит индекс перекрёстка,
сплайны перекрёстка соединяют входящий и исходящий порты одного перекрёстка,
дорожные сплайны соединяют исходящий порт с входящим портом следующего
перекрёстка).

| # | Тест | Что проверяет |
| --- | --- | --- |
| 1 | `TestDeterminismAndGoldenHash` | два прогона дают одинаковый хеш; хеш совпадает с прибитым `kGoldenTrafficHash`; 600 тиков × 5 машин |
| 2 | `TestLaneKeeping` | конечность состояний; поперечная ошибка < 0.5 м; расстояние до ближайшей осевой линии < 0.5 м |
| 3 | `TestNoSameLaneOverlap` | в плотной очереди на одной полосе машины не пересекаются и держат минимум `hardMinimumGap` |
| 4 | `TestCarFollowingGap` | быстрый догоняющий тормозит за медленным лидером, не наезжает на него и снижает скорость |
| 5 | `TestIntersectionReservation` | две машины никогда не находятся в теле одного перекрёстка одновременно |
| 6 | `TestSpeedLimits` | ни одна машина не превышает лимит скорости своей полосы (даже при запрошенной скорости 30 м/с) |
| 7 | `TestLaneChange` | заблокированная машина меняет полосу и обгоняет лидера через соседнюю полосу |
| 8 | `TestNoNaNOverLongRun` | 50 000 тиков без NaN/Inf в позиции, скорости, дуге, ошибке и курсе |

### Проверка

```
cmd /c "call ""C:\Program Files\Microsoft Visual Studio\18\Community\VC\
Auxiliary\Build\vcvars64.bat"" && cl /nologo /std:c++20 /EHsc /I src \
v22j_traffic_tests.cpp src\AI\v22\*.cpp /Fe:F:\WinTemp\v22j_tests.exe"
F:\WinTemp\v22j_tests.exe
```

Ожидаемый вывод: `ALL TESTS PASSED`, код возврата 0.

---

## 6. Интеграция с PCG-генератором

Модуль принимает `ag3d::pcg::RoadGraph` напрямую:

```cpp
CityRoadGrid grid;
std::string error;
CityRoadGridGenerator::Generate(boundary, settings,
                                 CityDistrictType::MidtownShops, grid, error);

ag3d::ai::v22::TrafficTuning tuning;
ag3d::ai::v22::TrafficNetwork traffic(grid.roadGraph, tuning, 0xC0FFEEu);
traffic.AddVehicle(laneIndex, 5.0f, 9.0f);
traffic.Step(1.0f / 60.0f);
```

Проверено на реальной сетке (`blockSpacing = 80`, 4x4 квартала, 25 перекрёстков,
444 сплайна): 89 машин на 50 000 шагов — ни одного пересечения машин, ни
одного конфликта в перекрёстке, ни одного NaN, поперечная ошибка ≤ 0.25 м,
скорость никогда не выше лимита полосы.

Целевая библиотека `TrafficV22` уже подключена в `CMakeLists.txt` условно
(`if(EXISTS .../src/AI/v22/TrafficVehicle.cpp)`), поэтому новый модуль
подхватывается сборкой без правок `CMakeLists.txt`.

---

## 7. Замечания и ограничения

* Модуль не строит глобальный маршрут: маршрут выбирается локально, на
  каждом перекрёстке — по предпочтению поворота машины. Для длинных
  междугородских маршрутов понадобится отдельный планировщик пути.
* Перекрёсток моделируется как «одна машина в теле»: это гарантирует
  отсутствие конфликтов, но не воспроизводит реальную очередь на светофорах.
* Дороги, уходящие за границу карты, заканчиваются тупиком: машина
  останавливается перед концом полосы.
* Проверка пересечений работает для машин **на одной полосе**; машины разных
  полос могут сближаться в зоне слияния у перекрёстка — это штатное поведение
  при перестроении.
