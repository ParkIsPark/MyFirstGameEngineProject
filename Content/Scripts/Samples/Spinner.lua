-- Attach to an actor with a mesh and optionally a PointLight component.
local Spinner = { Properties = { Speed = 90 } }

function Spinner:BeginPlay()
    self.light = self.Actor:GetComponent("PointLight")
    if not self.light then
        local lamp = World.Find("Light")
        if lamp then self.light = lamp:GetComponent("PointLight") end
    end
    self.count = 0
    self.counter = UI.AddText("Spawned: 0", { x = 16, y = 16, width = 220, height = 32 })
end

function Spinner:Flash()
    if not self.light then
        local lamp = World.Find("Light")
        if lamp then self.light = lamp:GetComponent("PointLight") end
    end
    if not self.light then return end
    self.light.Intensity = 5
    Log.Info("Spinner light flash")
    Wait(0.5)
    self.light.Intensity = 1
    Log.Info("Spinner light restored")
end

function Spinner:Tick(dt)
    local transform = self.Actor.Transform
    transform.Rotation = transform.Rotation + Vec3(0, self.Speed * dt, 0)
    if Input.IsKeyDown(Key.Space) then
        World.Spawn("Cube", { Location = transform.Location + Vec3(0, 2, 0) })
        self.count = self.count + 1
        self.counter:SetText("Spawned: " .. self.count)
        Log.Info("Spinner spawned " .. self.count)
    end
    if Input.WasPressed(Key.Space) then self:Flash() end
end

function Spinner:OnHit(other)
    self:Flash()
end

return Spinner
