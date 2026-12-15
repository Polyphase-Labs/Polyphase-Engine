-- PlayerController.lua
-- Moves the player and makes it jump.

PlayerController = {}

function PlayerController:Start()
    self.speed = 6.0
    self.jumpForce = 9.5
    self.grounded = false
    self.camera = self:FindChild("Camera", true)
end

function PlayerController:Tick(deltaTime)
    local move = Vec(0, 0, 0)

    if Input.IsKeyDown(Key.W) then
        move.z = move.z - 1
    end
    if Input.IsKeyDown(Key.S) then
        move.z = move.z + 1
    end
    if Input.IsKeyDown(Key.A) then
        move.x = move.x - 1
    end
    if Input.IsKeyDown(Key.D) then
        move.x = move.x + 1
    end

    local position = self:GetPosition()
    position = position + move * self.speed * deltaTime
    self:SetPosition(position)

    if self.grounded and Input.IsKeyJustDown(Key.Space) then
        self:Jump()
    end
end

function PlayerController:Jump()
    self.grounded = false
    self:AddImpulse(Vec(0, self.jumpForce, 0))
    Log.Debug("Jump!")
end
