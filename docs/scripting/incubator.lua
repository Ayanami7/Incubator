---@meta

--- Incubator 实体脚本 API 声明（仅用于 LuaLS 静态补全与类型检查，运行时不会加载此文件）。
--- 补全声明不会放宽引擎运行时白名单。
--- 引擎内置 print(...) 沿用标准 Lua 签名，运行时会将输出格式化写入 Script 日志模块并附脚本路径与实体标签。

---@class IncubatorEntity
local IncubatorEntity = {}

--- 在父坐标系下累加局部位置偏移，保留旋转与缩放；参数须为有限数值。
---@param x number
---@param y number
---@param z number
function IncubatorEntity:translate(x, y, z) end

--- 绕实体自身 Y 轴追加旋转（弧度），保留位置与缩放；参数须为有限数值。
---@param radians number
function IncubatorEntity:rotateY(radians) end

--- 读取父坐标系中的局部位置。
---@return number x
---@return number y
---@return number z
function IncubatorEntity:getPosition() end

--- 覆盖父坐标系中的局部位置，保留旋转与缩放；参数须为有限数值。
---@param x number
---@param y number
---@param z number
function IncubatorEntity:setPosition(x, y, z) end

--- 读取局部缩放。
---@return number x
---@return number y
---@return number z
function IncubatorEntity:getScale() end

--- 覆盖局部缩放（允许负值与零），保留位置与旋转；参数须为有限数值。
---@param x number
---@param y number
---@param z number
function IncubatorEntity:setScale(x, y, z) end

--- 读取实体原点在世界坐标系中的位置（含父级旋转与缩放，只读）。
---@return number x
---@return number y
---@return number z
function IncubatorEntity:getWorldPosition() end

--- 返回实体自身 visible 标记，与父级可见性、视锥和渲染结果无关。
---@return boolean
function IncubatorEntity:isVisible() end

--- 设置实体自身可见性（仅接受 boolean）；隐藏后脚本仍继续更新。
---@param visible boolean
function IncubatorEntity:setVisible(visible) end

--- 返回当前实体的 UTF-8 名称原值（不拼接 ID）。
---@return string
function IncubatorEntity:getName() end

---@class IncubatorBehaviour
---@field entity IncubatorEntity
---@field start? fun(self: IncubatorBehaviour, entity: IncubatorEntity)
---@field update? fun(self: IncubatorBehaviour, dt: number)

---@class IncubatorInput
Input = {}

--- 返回世界 X、Z 方向的移动意图（W/S 为 -Z/+Z，A/D 为 -X/+X）。
--- 合成长度超过 1 时归一化；顶层及 start 阶段固定返回 (0, 0)。
---@return number x
---@return number z
function Input.movement() end
