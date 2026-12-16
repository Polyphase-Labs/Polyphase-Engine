--- @meta

---@class HttpHandle
HttpHandle = {}

function HttpHandle:Cancel() end

---@return boolean
function HttpHandle:IsCancelled() end

---@return integer, integer
function HttpHandle:GetProgress() end
