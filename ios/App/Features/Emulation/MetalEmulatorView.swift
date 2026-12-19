import SwiftUI
import MetalKit
import RomMulusCore

private let emulatorMetalShaderSource = """
#include <metal_stdlib>
using namespace metal;

struct VertexOut {
    float4 position [[position]];
    float2 texCoord;
};

struct FrameUniforms {
    float2 viewportSize;
    float2 frameSize;
    float scanlinesEnabled;
    float sharpFilter;
    float pad0;
    float pad1;
};

vertex VertexOut rommVertex(uint vertexID [[vertex_id]],
                            constant float4 *quadVertices [[buffer(0)]]) {
    VertexOut out;
    float4 v = quadVertices[vertexID];
    out.position = float4(v.xy, 0.0, 1.0);
    out.texCoord = v.zw;
    return out;
}

fragment float4 rommFragment(VertexOut in [[stage_in]],
                             texture2d<float> frameTex [[texture(0)]],
                             constant FrameUniforms &u [[buffer(0)]]) {
    constexpr sampler nearestSampler(address::clamp_to_edge, filter::nearest);
    constexpr sampler linearSampler(address::clamp_to_edge, filter::linear);
    float4 color = (u.sharpFilter > 0.5)
        ? frameTex.sample(nearestSampler, in.texCoord)
        : frameTex.sample(linearSampler, in.texCoord);

    if (u.scanlinesEnabled > 0.5 && u.frameSize.y > 0.0) {
        // Band-limited cosine CRT scanlines locked to native console pixel rows with
        // fwidth() attenuation so non-integer scales (e.g. GBA 160p on Retina) stay
        // completely uniform with zero moire clustering.
        float rowCoord = in.texCoord.y * u.frameSize.y;
        float pixelsPerRow = 1.0 / max(fwidth(rowCoord), 0.0001);
        float fade = clamp((pixelsPerRow - 1.5) / 1.5, 0.0, 1.0);
        float wave = 0.5 - 0.5 * cos(rowCoord * 6.28318530718);
        float shaped = pow(wave, 0.75);
        float mask = mix(1.0, mix(0.68, 1.0, shaped), fade);
        color.rgb *= mask;
    }
    return float4(color.rgb, 1.0);
}
"""

private struct FrameUniforms {
    var viewportSize: SIMD2<Float>
    var frameSize: SIMD2<Float>
    var scanlinesEnabled: Float
    var sharpFilter: Float
    var pad0: Float = 0
    var pad1: Float = 0
}

final class MetalEmulatorRenderer: NSObject, MTKViewDelegate {
    private let device: MTLDevice?
    private let commandQueue: MTLCommandQueue?
    private var pipelineState: MTLRenderPipelineState?
    private var texture: MTLTexture?

    private let lock = NSLock()
    private var stagingRGBA: [UInt8] = []
    private var frameWidth: Int = 0
    private var frameHeight: Int = 0
    private var aspectRatio: Double = 4.0 / 3.0
    private var hasNewFrame: Bool = false
    private var lastRenderedOptions: EmulationVideoOptions?
    private var lastDrawableSize: CGSize = .zero

    var videoOptions: EmulationVideoOptions = EmulationVideoOptions()

    override init() {
        let dev = MTLCreateSystemDefaultDevice()
        self.device = dev
        self.commandQueue = dev?.makeCommandQueue()
        super.init()
        buildPipeline()
    }

    private func buildPipeline() {
        guard let device else { return }
        guard let library = try? device.makeLibrary(source: emulatorMetalShaderSource, options: nil),
              let vertexFn = library.makeFunction(name: "rommVertex"),
              let fragmentFn = library.makeFunction(name: "rommFragment") else { return }

        let desc = MTLRenderPipelineDescriptor()
        desc.vertexFunction = vertexFn
        desc.fragmentFunction = fragmentFn
        desc.colorAttachments[0].pixelFormat = .bgra8Unorm
        pipelineState = try? device.makeRenderPipelineState(descriptor: desc)
    }

    func updateFrame(rgbaBytes: UnsafePointer<UInt8>, width: UInt32, height: UInt32, aspectRatio: Double) {
        let w = Int(width)
        let h = Int(height)
        let count = w * h * 4
        guard w > 0, h > 0, count > 0 else { return }

        lock.lock()
        if stagingRGBA.count != count {
            stagingRGBA = [UInt8](repeating: 0, count: count)
        }
        stagingRGBA.withUnsafeMutableBytes { dst in
            dst.baseAddress?.copyMemory(from: rgbaBytes, byteCount: count)
        }
        frameWidth = w
        frameHeight = h
        self.aspectRatio = aspectRatio > 0 ? aspectRatio : Double(w) / Double(h)
        hasNewFrame = true
        lock.unlock()
    }

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    func draw(in view: MTKView) {
        guard let device,
              let commandQueue,
              let pipelineState else { return }

        lock.lock()
        let w = frameWidth
        let h = frameHeight
        let aspect = aspectRatio
        let dirty = hasNewFrame
        let needsRedraw = dirty
            || lastRenderedOptions != videoOptions
            || lastDrawableSize != view.drawableSize
        if !needsRedraw {
            lock.unlock()
            return
        }
        if dirty && w > 0 && h > 0 {
            if texture == nil || texture?.width != w || texture?.height != h {
                let texDesc = MTLTextureDescriptor.texture2DDescriptor(
                    pixelFormat: .rgba8Unorm,
                    width: w,
                    height: h,
                    mipmapped: false
                )
                texDesc.usage = [.shaderRead]
                texture = device.makeTexture(descriptor: texDesc)
            }
            if let texture {
                stagingRGBA.withUnsafeBytes { ptr in
                    if let base = ptr.baseAddress {
                        texture.replace(
                            region: MTLRegionMake2D(0, 0, w, h),
                            mipmapLevel: 0,
                            withBytes: base,
                            bytesPerRow: w * 4
                        )
                    }
                }
            }
            hasNewFrame = false
        }
        let activeTex = texture
        lock.unlock()

        guard let drawable = view.currentDrawable,
              let passDesc = view.currentRenderPassDescriptor else { return }
        lastRenderedOptions = videoOptions
        lastDrawableSize = view.drawableSize

        passDesc.colorAttachments[0].clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1)

        guard let cmdBuffer = commandQueue.makeCommandBuffer(),
              let encoder = cmdBuffer.makeRenderCommandEncoder(descriptor: passDesc) else { return }

        if let activeTex, w > 0, h > 0 {
            let vw = Float(max(1.0, view.drawableSize.width))
            let vh = Float(max(1.0, view.drawableSize.height))
            let quad = computeQuad(viewWidth: vw, viewHeight: vh, frameW: Float(w), frameH: Float(h), aspect: Float(aspect))

            var uniforms = FrameUniforms(
                viewportSize: SIMD2<Float>(vw, vh),
                frameSize: SIMD2<Float>(Float(w), Float(h)),
                scanlinesEnabled: videoOptions.scanlinesEnabled ? 1.0 : 0.0,
                sharpFilter: videoOptions.sharpFilter ? 1.0 : 0.0
            )

            encoder.setRenderPipelineState(pipelineState)
            encoder.setVertexBytes(quad, length: MemoryLayout<SIMD4<Float>>.stride * quad.count, index: 0)
            encoder.setFragmentTexture(activeTex, index: 0)
            encoder.setFragmentBytes(&uniforms, length: MemoryLayout<FrameUniforms>.stride, index: 0)
            encoder.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        }

        encoder.endEncoding()
        cmdBuffer.present(drawable)
        cmdBuffer.commit()
    }

    private func computeQuad(viewWidth: Float, viewHeight: Float, frameW: Float, frameH: Float, aspect: Float) -> [SIMD4<Float>] {
        let safeAspect = aspect > 0.1 ? aspect : (frameW / max(1.0, frameH))
        var targetW: Float
        var targetH: Float

        if videoOptions.integerScaling && frameW > 0 && frameH > 0 {
            // Integer vertical scaling honoring the core's display aspect ratio (e.g. 4:3 for SNES,
            // even when Snes9x outputs 512x224 hi-res pixels — prevents horizontal warping).
            var scaleY = max(1, Int(floor(viewHeight / frameH)))
            while scaleY > 1 && (Float(scaleY) * frameH * safeAspect) > viewWidth {
                scaleY -= 1
            }
            targetH = Float(scaleY) * frameH
            targetW = targetH * safeAspect
            if targetW > viewWidth {
                targetW = viewWidth
                targetH = targetW / safeAspect
            }
            if targetH > viewHeight {
                targetH = viewHeight
                targetW = targetH * safeAspect
            }
        } else {
            let viewAspect = viewWidth / viewHeight
            if viewAspect > safeAspect {
                targetH = viewHeight
                targetW = targetH * safeAspect
            } else {
                targetW = viewWidth
                targetH = targetW / safeAspect
            }
        }

        let nx = targetW / viewWidth
        let ny = targetH / viewHeight

        return [
            SIMD4<Float>(-nx, -ny, 0, 1),
            SIMD4<Float>( nx, -ny, 1, 1),
            SIMD4<Float>(-nx,  ny, 0, 0),
            SIMD4<Float>( nx,  ny, 1, 0),
        ]
    }
}

struct MetalEmulatorView: UIViewRepresentable {
    let renderer: MetalEmulatorRenderer
    let videoOptions: EmulationVideoOptions

    func makeUIView(context: Context) -> MTKView {
        let mtkView = MTKView(frame: .zero, device: MTLCreateSystemDefaultDevice())
        mtkView.colorPixelFormat = .bgra8Unorm
        mtkView.framebufferOnly = true
        mtkView.preferredFramesPerSecond = 60
        mtkView.isPaused = false
        mtkView.enableSetNeedsDisplay = false
        mtkView.delegate = renderer
        renderer.videoOptions = videoOptions
        return mtkView
    }

    func updateUIView(_ uiView: MTKView, context: Context) {
        renderer.videoOptions = videoOptions
        if uiView.isPaused {
            uiView.isPaused = false
        }
    }
}
