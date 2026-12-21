# ECS 实体与组件

`Incubator::ECS` 提供单线程实体管理和按类型组合查询。入口是 [registry.h](../../src/runtime/ecs/registry.h)，只传递句柄时可单独包含 [entity.h](../../src/runtime/ecs/entity.h)。每个 [Scene](./scene.md#实体身份与结构约定) 独立持有一个 Registry，通过逻辑 ID 查询内部句柄。`Scene::EntityId` 与 `ECS::Entity` 不可互换。

## 使用示例

```cpp
#include "runtime/ecs/registry.h"

struct Position { float x; };
struct Velocity { float dx; };

void example()
{
    Incubator::ECS::Registry registry;
    const auto player = registry.create();
    registry.emplace<Position>(player, 0.0f);
    registry.emplace<Velocity>(player, 2.0f);

    registry.view<Position, Velocity>().each(
        [](Incubator::ECS::Entity, Position& p, const Velocity& v) { p.x += v.dx; });
    // 此时 registry.get<Position>(player).x 为 2.0f。
    registry.destroy(player);
}
```

## 实体与组件生命周期

每个 Registry 独立持有槽位和组件池，可移动、不可复制。`Entity` 包含 32 位索引和 32 位代数，默认句柄无效。不同 Registry 可能产生数值相同的句柄，调用方负责区分归属。

| 操作 | 行为 |
|---|---|
| `create()`、`size()`、`valid(e)` | 创建空实体、读取存活数量、校验槽位与代数 |
| `destroy(e)`、`clear()` | 先释放关联组件再回收槽位。销毁无效实体返回 false，清空后旧句柄失效 |
| `emplace<T>(e, args...)` | 原位构造并返回引用。无效实体抛 `std::out_of_range`，重复添加抛 `std::logic_error` 并保留原值 |
| `get<T>(e)`、`tryGet<T>(e)` | 返回引用或指针，const Registry 只允许读取。实体无效或组件缺失时分别抛 `std::out_of_range` 或返回 nullptr |
| `has<T>(e)`、`remove<T>(e)` | 判断存在或移除组件。无效实体或缺失组件均返回 false |
| `components<T>()` | 借用单类组件的只读连续序列，缺少组件池时为空。适合只检查组件值且需要提前结束的查询，结构修改后须重新获取 |

组件构造、移动和析构期间禁止再次修改所属 Registry 的结构。嵌套的创建、添加组件和移动构造抛出 `std::logic_error`，销毁实体和移除组件返回 false，清空和移动赋值不执行。独立 Registry 不受影响。

组件使用不带 cv 限定的非引用对象类型，移动构造、移动赋值和析构均需保证不抛异常。支持仅移动类型。布尔标志用含 bool 字段的结构体表示，组件池不支持裸 bool。

## View 与借用期

`registry.view<A, B>().each(callback)` 只访问同时具有 A 和 B 的实体，每个匹配实体访问一次。查询需要至少一个组件类型，类型不能重复。回调依次接收实体值和查询顺序对应的组件引用。可变 Registry 提供可写引用，const Registry 提供只读引用。`each` 返回 void，回调返回值不会中止遍历。

创建 View 时一次性查找各类型的池，选取最小池作为遍历入口，大小相同时取查询中靠前的池。缺失任意池时结果为空。查询按完整句柄匹配，不生成结果数组。交换删除会改变紧密数组顺序，业务代码不能依赖访问顺序。

View、组件指针和引用均为借用。遍历期间只允许修改已有组件的值。需要删除实体时，可先记录句柄，遍历结束后再删除。增删实体或组件、清空或移动 Registry 后重新查询。Registry 销毁后所有借用失效。

Scene 恢复快照时可重建整个 Registry。恢复前的内部句柄和组件引用随旧存储失效。应用应使用逻辑 ID 重新调用 `Scene::lookup()`，按公开顺序遍历时使用 `entityCount()` 和 `entityAt()`。
