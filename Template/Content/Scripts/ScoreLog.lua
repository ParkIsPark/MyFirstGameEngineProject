return {
    Initialize = function(self)
        self.logged = false
        Engine.Log("ScoreLog Initialize")
    end,
    Tick = function(self, dt)
        if not self.logged then
            self.logged = true
            Engine.Log("ScoreLog Tick")
        end
    end,
    Deinitialize = function(self) Engine.Log("ScoreLog Deinitialize") end
}
