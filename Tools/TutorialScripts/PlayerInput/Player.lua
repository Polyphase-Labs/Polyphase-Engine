-- Player.lua: move a cube with PlayerInput actions
Player = {}

function Player:Create()
    self.speed = 6.0
    self.jumpSpeed = 9.0
    self.gravity = -25.0
    self.velocityY = 0.0
end

function Player:Tick(deltaTime)
    local pos = self:GetPosition()

    -- KeepHeld actions stay active for as long as the key is down
    if PlayerInput.IsActive("Player", "MoveRight") then
        pos.x = pos.x + self.speed * deltaTime
    end
    if PlayerInput.IsActive("Player", "MoveLeft") then
        pos.x = pos.x - self.speed * deltaTime
    end

    -- SinglePress actions are active for one frame per press
    local onGround = pos.y <= 0.0
    if onGround and PlayerInput.WasJustActivated("Player", "Jump") then
        self.velocityY = self.jumpSpeed
    end

    self.velocityY = self.velocityY + self.gravity * deltaTime
    pos.y = pos.y + self.velocityY * deltaTime
    if pos.y < 0.0 then
        pos.y = 0.0
        self.velocityY = 0.0
    end

    self:SetPosition(pos)
end
