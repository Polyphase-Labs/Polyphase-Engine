--- @meta

---@class Quad : Widget
Quad = {}

---@param texture? Texture
function Quad:SetTexture(texture) end

---@return Asset
function Quad:GetTexture() end

---@param tl Vector
---@param tr Vector
---@param bl Vector
---@param br Vector
function Quad:SetVertexColors(tl, tr, bl, br) end

---@param value Vector
function Quad:SetUvScale(value) end

---@return Vector
function Quad:GetUvScale() end

---@param value Vector
function Quad:SetUvOffset(value) end

---@return Vector
function Quad:GetUvOffset() end

---@param radius number
function Quad:SetCornerRadius(radius) end

---@return number
function Quad:GetCornerRadius() end

---@param width number
function Quad:SetBorderWidth(width) end

---@return number
function Quad:GetBorderWidth() end

---@param color Vector
function Quad:SetBorderColor(color) end

---@return Vector
function Quad:GetBorderColor() end
