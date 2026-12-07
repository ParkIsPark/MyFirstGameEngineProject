// Current recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name RenderGraphTest
// GL-free tests for graph culling, resource lifetime, pooling and command-list boundaries.
#include "FRDGBuilder.h"
#include "FRDGResourcePool.h"
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

static void Check(bool ok, const char* what) { if (!ok) { std::cerr << "FAIL " << what << '\n'; std::exit(1); } }
static std::vector<std::pair<ERHIAccess,ERHIAccess>>* transitionLog = nullptr;
struct FTexture final : FRHITexture {
    FTexture(const FRHITextureDesc& d, unsigned n, const std::uint64_t* active = nullptr,
             unsigned* releases = nullptr, unsigned* abandons = nullptr)
        : FRHITexture(d), id(n), activeGeneration(active), generation(active ? *active : 0),
          released(releases), abandoned(abandons) {}
    ~FTexture() override {
        if (activeGeneration && *activeGeneration == generation) ++*released;
        else if (activeGeneration) ++*abandoned;
    }
    unsigned NativeHandle() const override { return id; }
    unsigned id; const std::uint64_t* activeGeneration; std::uint64_t generation;
    unsigned* released; unsigned* abandoned;
};
struct FDevice final : FRHIDevice {
    glm::mat4 ClipSpaceCorrection() const override { return glm::mat4(1.0f); }
    std::unique_ptr<FRHICommandList> CreateCommandList() override { return {}; }
    bool ReadbackTexture(FRHITexture&, FRHIReadbackCallback callback) override { FRHIReadbackResult r; r.error="unsupported"; callback(std::move(r)); return false; }
    bool RequestBackbufferReadback(FRHIReadbackCallback callback) override { FRHIReadbackResult r; r.error="unsupported"; callback(std::move(r)); return false; }
    void PumpReadbacks() override {}
    void FlushReadbacks() override {}
    bool DebugReadbackTexture(FRHITexture&, std::vector<std::uint8_t>&, std::string&) override { return false; }
    unsigned creates=0, releases=0, abandons=0; std::uint64_t generation=1;
    std::unique_ptr<FRHITexture> CreateTexture(const FRHITextureDesc& d) override {
        return std::make_unique<FTexture>(d,++creates,&generation,&releases,&abandons);
    }
    std::unique_ptr<FRHIBuffer> CreateBuffer(ERHIBufferUsage,const void*,std::size_t) override { return {}; }
    bool UpdateBuffer(FRHIBuffer&,const void*,std::size_t) override { return false; }
    FRHIGraphicsPipeline* GetOrCreatePipeline(const FRHIGraphicsPipelineDesc&,std::string&) override { return nullptr; }
    bool UpdateTextureAnisotropy(FRHITexture&,float) override { return false; }
    bool DrainErrors() override { return true; }
    void GeometryLimits(int&,int&) const override {}
    std::uint64_t ContextGeneration() const override { return generation; }
};
struct FCommand final : FRHICommandList {
    explicit FCommand(std::vector<std::string>* e) : events(e) { events->push_back("open"); }
    ~FCommand() override { events->push_back("close"); }
    void Transition(FRHITexture&, ERHIAccess before, ERHIAccess after) override { if (transitionLog) transitionLog->push_back({before,after}); }
    void BeginRenderPass(const FRHIRenderPassDesc&) override { events->push_back("begin"); }
    void EndRenderPass() override { events->push_back("end"); }
    void SetPipeline(FRHIGraphicsPipeline&) override {}
    void SetCullMode(ERHICullMode) override {}
    void SetVertexInput(const FRHIBuffer&,const FRHIVertexLayout&,const FRHIBuffer*) override {}
    void SetInstanceInput(FRHIBuffer&,const FRHIVertexLayout&,std::uint32_t) override {}
    void SetTexture(unsigned,const FRHITexture&) override {}
    void SetUniform(int,int) override {} void SetUniform(int,unsigned) override {} void SetUniform(int,float) override {}
    void SetUniform(int,const glm::vec2&) override {} void SetUniform(int,const glm::vec3&) override {} void SetUniform(int,const glm::vec4&) override {}
    void SetUniform(int,const glm::mat3&) override {} void SetUniform(int,const glm::mat4&) override {}
    void SetUniformArray(int,const glm::vec3*,std::uint32_t) override {}
    void DrawIndexed(std::uint32_t,std::uint32_t) override {} void Draw(std::uint32_t) override {}
    void DrawIndexedInstanced(std::uint32_t,std::uint32_t,std::uint32_t) override {}
    bool CheckError(const char*,std::string&) override { return true; }
    std::vector<std::string>* events;
};
struct FParameters { std::vector<FRDGPassAccess> accesses; };
static FRHITextureDesc Desc() { FRHITextureDesc d; d.width=32; d.height=32; d.renderTarget=true; return d; }
static FRDGPassAccess Access(FRDGTextureHandle h,ERDGAccess a, ERHILoadOp l=ERHILoadOp::DontCare) { return {h,a,l,ERHIStoreOp::Store}; }
static void Run(FRDGBuilder& graph, std::vector<std::string>& events) {
    graph.Execute([&events]() -> std::unique_ptr<FRHICommandList> { return std::make_unique<FCommand>(&events); });
}
int main() {
    FDevice device; std::vector<std::string> events;
    {
        FDevice d; FRDGResourcePool pool; FRDGBuilder graph(d,pool,1); FTexture external(Desc(),888);
        auto h=graph.RegisterExternalTexture(&external,"external",ERHIAccess::ShaderRead,ERHIAccess::Present);
        FParameters write{{Access(h,ERDGAccess::Write)}}; FParameters read{{Access(h,ERDGAccess::Read)}};
        std::vector<std::pair<ERHIAccess,ERHIAccess>> transitions; transitionLog=&transitions;
        graph.AddPass("write",&write,ERDGPassFlags::NeverCull,[](FRHICommandList&) {});
        graph.AddPass("write-again",&write,ERDGPassFlags::NeverCull,[](FRHICommandList&) {});
        graph.AddPass("read",&read,ERDGPassFlags::NeverCull,[](FRHICommandList&) {});
        Run(graph,events); transitionLog=nullptr;
        Check(transitions==std::vector<std::pair<ERHIAccess,ERHIAccess>>({{ERHIAccess::ShaderRead,ERHIAccess::RenderTarget},{ERHIAccess::RenderTarget,ERHIAccess::RenderTarget},{ERHIAccess::RenderTarget,ERHIAccess::ShaderRead},{ERHIAccess::ShaderRead,ERHIAccess::Present}}),"external initial, write hazard, pass and final transition order");
    }
    {
        FDevice d; FRDGResourcePool pool; pool.BeginFrame(1);
        auto flat=Desc(); auto cube=flat; cube.cube=true;
        auto* first=pool.Acquire(d,flat); const auto firstName=first->NativeHandle(); pool.Release(first);
        auto* second=pool.Acquire(d,cube);
        Check(second->NativeHandle()!=firstName && d.creates==2,"cube and 2D descriptors cannot alias");
        pool.Release(second);
    }
    {
        FRDGResourcePool pool; FRDGBuilder graph(device,pool,1); FTexture external(Desc(),999);
        auto out=graph.RegisterExternalTexture(&external,"output");
        Check(graph.RegisterExternalTexture(&external,"again").index==out.index && graph.FindExternalTexture(&external).index==out.index,"external dedup");
        auto dead=graph.CreateTexture(Desc(),"dead"); auto mid=graph.CreateTexture(Desc(),"mid");
        int calls=0; FParameters unused{{Access(dead,ERDGAccess::Write)}}; FParameters produce{{Access(mid,ERDGAccess::Write)}};
        FParameters present{{Access(mid,ERDGAccess::Read),Access(out,ERDGAccess::Write)}};
        graph.AddPass("dead-pass",&unused,ERDGPassFlags::None,[p=&calls](FRHICommandList&) { *p+=100; });
        graph.AddPass("produce",&produce,ERDGPassFlags::None,[p=&calls](FRHICommandList&) { ++*p; });
        graph.AddPass("present",&present,ERDGPassFlags::None,[p=&calls](FRHICommandList&) { ++*p; });
        Run(graph,events); auto dump=graph.Dump();
        Check(calls==2 && dump.find("dead-pass")!=std::string::npos && dump.find("culled")!=std::string::npos,"culling and dump");
        Check(dump.find("RayEffects")==std::string::npos,"RT off excludes ray pass");
    }
    {
        FDevice d; FRDGResourcePool pool; std::vector<unsigned> seen;
        for (int frame=0;frame<2;++frame) {
            FRDGBuilder graph(d,pool,1); auto a=graph.CreateTexture(Desc(),"a"); auto b=graph.CreateTexture(Desc(),"b");
            FParameters aw{{Access(a,ERDGAccess::Write)}}; FParameters ar{{Access(a,ERDGAccess::Read)}};
            FParameters bw{{Access(b,ERDGAccess::Write)}}; FParameters br{{Access(b,ERDGAccess::Read)}};
            auto* g=&graph; auto* result=&seen;
            graph.AddPass("aw",&aw,ERDGPassFlags::NeverCull,[g,a,result](FRHICommandList&) { result->push_back(g->GetTexture(a)->NativeHandle()); });
            graph.AddPass("ar",&ar,ERDGPassFlags::NeverCull,[](FRHICommandList&) {});
            graph.AddPass("bw",&bw,ERDGPassFlags::NeverCull,[g,b,result](FRHICommandList&) { result->push_back(g->GetTexture(b)->NativeHandle()); });
            graph.AddPass("br",&br,ERDGPassFlags::NeverCull,[](FRHICommandList&) {});
            Run(graph,events);
            Check(seen[frame*2]==seen[frame*2+1],"nonoverlapping alias");
            Check(d.creates==1,"stable pool across frames");
        }
        Check(seen[0]==seen[2],"same texture across frames");
    }
    {
        FDevice d; FRDGResourcePool pool; FRDGBuilder graph(d,pool,1); auto a=graph.CreateTexture(Desc(),"a"); auto b=graph.CreateTexture(Desc(),"b");
        FParameters aw{{Access(a,ERDGAccess::Write)}}; FParameters bw{{Access(b,ERDGAccess::Write)}};
        FParameters both{{Access(a,ERDGAccess::Read),Access(b,ERDGAccess::Read)}}; auto* g=&graph; unsigned ids[2]={}; auto* p=ids;
        graph.AddPass("aw",&aw,ERDGPassFlags::NeverCull,[g,a,p](FRHICommandList&) { p[0]=g->GetTexture(a)->NativeHandle(); });
        graph.AddPass("bw",&bw,ERDGPassFlags::NeverCull,[g,b,p](FRHICommandList&) { p[1]=g->GetTexture(b)->NativeHandle(); });
        graph.AddPass("both",&both,ERDGPassFlags::NeverCull,[](FRHICommandList&) {}); Run(graph,events);
        Check(ids[0]!=ids[1] && d.creates==2,"overlap cannot alias");
    }
    {
        FDevice d; FRDGResourcePool pool; FRDGBuilder graph(d,pool,1); auto t=graph.CreateTexture(Desc(),"extracted");
        FParameters write{{Access(t,ERDGAccess::Write)}}; FParameters none; FRHITexture* extracted=nullptr; auto* log=&events; events.clear();
        graph.AddPass("before",&none,ERDGPassFlags::NeverCull,[log](FRHICommandList&) { log->push_back("before"); });
        graph.AddPass("ray",&none,static_cast<ERDGPassFlags>(static_cast<unsigned>(ERDGPassFlags::NeverCull)|static_cast<unsigned>(ERDGPassFlags::NoCommandList)),[log]() { log->push_back("ray"); });
        graph.AddPass("after",&write,ERDGPassFlags::None,[log](FRHICommandList&) { log->push_back("after"); });
        graph.QueueTextureExtraction(t,&extracted); Run(graph,events);
        Check(events==std::vector<std::string>({"open","before","close","ray","open","after","close"}),"command-list boundary");
        Check(extracted && extracted->NativeHandle()!=0,"extraction");
    }
    {
        FDevice d; FRDGResourcePool pool; FRHITexture* exported=nullptr;
        {
            FRDGBuilder graph(d,pool,1); auto h=graph.CreateTexture(Desc(),"export");
            FParameters write{{Access(h,ERDGAccess::Write)}};
            graph.AddPass("write",&write,ERDGPassFlags::None,[](FRHICommandList&) {});
            graph.QueueTextureExtraction(h,&exported); Run(graph,events);
        }
        {
            FRDGBuilder graph(d,pool,1); auto h=graph.CreateTexture(Desc(),"next");
            FParameters write{{Access(h,ERDGAccess::Write)}};
            graph.AddPass("write",&write,ERDGPassFlags::NeverCull,[](FRHICommandList&) {}); Run(graph,events);
            Check(d.creates==2,"extracted resource remains pinned");
        }
        pool.ReleaseExtraction(exported);
        {
            FRDGBuilder graph(d,pool,1); auto h=graph.CreateTexture(Desc(),"reuse");
            FParameters write{{Access(h,ERDGAccess::Write)}};
            graph.AddPass("write",&write,ERDGPassFlags::NeverCull,[](FRHICommandList&) {}); Run(graph,events);
            Check(d.creates==2,"released extraction can be reused");
        }
        d.generation=2;
        { FRDGBuilder graph(d,pool,2); Check(d.abandons==2 && d.releases==0,"generation change abandons old resources"); }
    }
    {
        FDevice d; FRDGResourcePool pool; FRDGBuilder graph(d,pool,1); FTexture external(Desc(),500);
        auto h=graph.RegisterExternalTexture(&external,"viewport"); FParameters p{{Access(h,ERDGAccess::Write,ERHILoadOp::Clear)}}; events.clear(); auto* log=&events;
        graph.AddPass("raster",&p,ERDGPassFlags::Raster,[log](FRHICommandList&) { log->push_back("draw"); });
        Run(graph,events); Check(events==std::vector<std::string>({"open","begin","draw","end","close"}),"raster render-pass boundary");
    }
    {
        for (auto load : {ERHILoadOp::Load, ERHILoadOp::Clear}) {
            FDevice d; FRDGResourcePool pool; FRDGBuilder graph(d,pool,1); FTexture external(Desc(),700);
            auto h=graph.CreateTexture(Desc(),"load-dependency"); auto out=graph.RegisterExternalTexture(&external,"out");
            FParameters producer{{Access(h,ERDGAccess::Write,ERHILoadOp::Clear)}};
            FParameters overwrite{{Access(h,ERDGAccess::Write,load)}};
            FParameters output{{Access(h,ERDGAccess::Read),Access(out,ERDGAccess::Write)}};
            int producerCalls=0; auto* calls=&producerCalls;
            graph.AddPass("producer",&producer,ERDGPassFlags::None,[calls](FRHICommandList&) { ++*calls; });
            graph.AddPass("overwrite",&overwrite,ERDGPassFlags::None,[](FRHICommandList&) {});
            graph.AddPass("output",&output,ERDGPassFlags::None,[](FRHICommandList&) {});
            Run(graph,events);
            Check(producerCalls==(load==ERHILoadOp::Load ? 1 : 0),"Load keeps producer; Clear culls producer");
        }
    }
    {
        FDevice d; FRDGResourcePool pool; pool.BeginFrame(1);
        auto* pinned=pool.Acquire(d,Desc()); pool.PinExtraction(pinned); pool.Release(pinned);
        auto* unused=pool.Acquire(d,Desc()); pool.Release(unused);
        for (std::uint64_t i=0;i<FRDGResourcePool::TrimAfterFrames-1;++i) pool.BeginFrame(1);
        Check(d.releases==0 && pool.ReleaseCount()==0,"Trim retains unused textures before deadline");
        pool.BeginFrame(1);
        Check(d.releases==1 && pool.ReleaseCount()==1,"Trim releases unused texture at deadline but keeps extraction");
        pool.ReleaseExtraction(pinned);
        for (std::uint64_t i=0;i<FRDGResourcePool::TrimAfterFrames;++i) pool.BeginFrame(1);
        Check(d.releases==2 && pool.ReleaseCount()==2,"released extraction is trimmed after deadline");
    }
    {
        FDevice d; FRDGResourcePool pool; pool.BeginFrame(1);
        auto* first=pool.Acquire(d,Desc()); pool.Release(first); pool.Reset(1);
        Check(d.releases==1 && pool.ReleaseCount()==1,"Reset counts current-generation deletion");
        pool.BeginFrame(1); auto* stale=pool.Acquire(d,Desc()); pool.Release(stale); d.generation=2; pool.Reset(2);
        Check(d.abandons==1 && pool.ReleaseCount()==1,"Reset abandons stale generation without release count");
    }
    std::cout << "RenderGraphTest passed\n";
}
