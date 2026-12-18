import SwiftUI
import CoreImage.CIFilterBuiltins
import RomMulusCore

/// 10-foot Apple TV Onboarding with prominent phone-assisted QR / OIDC sign-in and password fallback.
struct TvOnboardingView: View {
    @StateObject private var vm: OnboardingViewModel
    @Environment(\.rommPalette) private var palette

    init(container: AppContainer) {
        _vm = StateObject(wrappedValue: OnboardingViewModel(container: container))
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            HStack(spacing: 80) {
                // Brand column
                VStack(alignment: .leading, spacing: 20) {
                    ZStack {
                        Circle()
                            .fill(palette.romm600.opacity(0.45))
                            .frame(width: 130, height: 130)
                        Image(systemName: "gamecontroller.fill")
                            .font(.system(size: 64))
                            .foregroundStyle(palette.romm200)
                    }
                    Text("RomMulus")
                        .font(.system(size: 64, weight: .bold, design: .rounded))
                        .foregroundStyle(palette.textPrimary)
                    Text("Play & stream your self-hosted RomM library on Apple TV.")
                        .font(.title3)
                        .foregroundStyle(palette.textSecondary)
                        .frame(maxWidth: 480, alignment: .leading)
                }

                // Interactive card column
                VStack(alignment: .leading, spacing: 24) {
                    switch vm.step {
                    case .enterServer:
                        serverStep
                    case .chooseAuthMethod(let hb):
                        authStep(hb)
                    case .qrLogin(let info):
                        qrStep(info)
                    }

                    if let error = vm.errorMessage {
                        Label(error, systemImage: "exclamationmark.triangle.fill")
                            .font(.callout)
                            .foregroundStyle(.red)
                    }
                }
                .padding(44)
                .frame(width: 780)
                .background(palette.cardSurface)
                .overlay(RoundedRectangle(cornerRadius: 28).stroke(palette.cardBorder, lineWidth: 1.5))
                .clipShape(RoundedRectangle(cornerRadius: 28))
            }
            .padding(80)
        }
    }

    private var serverStep: some View {
        VStack(alignment: .leading, spacing: 22) {
            Text("Connect to RomM Server")
                .font(.title2.bold())
                .foregroundStyle(palette.textPrimary)
            Text("Enter your self-hosted RomM server URL. HTTPS is used by default; plain HTTP is permitted for local LAN servers only.")
                .font(.callout)
                .foregroundStyle(palette.textSecondary)

            TextField("https://romm.example.com", text: $vm.serverInput)
                .textInputAutocapitalization(.never)
                .autocorrectionDisabled()
                .keyboardType(.URL)

            Button {
                Task { await vm.probeServer() }
            } label: {
                if vm.isLoading { ProgressView() }
                else { Text("Continue").frame(maxWidth: .infinity) }
            }
            .buttonStyle(.borderedProminent)
            .disabled(vm.isLoading)
        }
    }

    private func authStep(_ hb: HeartbeatResponse) -> some View {
        VStack(alignment: .leading, spacing: 20) {
            HStack {
                VStack(alignment: .leading, spacing: 4) {
                    Text(vm.normalizedOrigin).font(.headline).foregroundStyle(palette.textPrimary)
                    if let ver = hb.version {
                        Text("RomM v\(ver)").font(.callout).foregroundStyle(palette.romm300)
                    }
                }
                Spacer()
                Button("Change Server") { vm.goBackToServer() }
            }

            if vm.privateLanHttpWarning {
                Label("Local LAN HTTP connection (unencrypted).", systemImage: "lock.open.trianglebadge.exclamationmark")
                    .font(.callout)
                    .foregroundStyle(.orange)
            }

            if vm.kioskModeAvailable {
                Button {
                    Task { await vm.continueInKioskMode() }
                } label: {
                    Label("Continue Without Sign-In (Public Demo)", systemImage: "play.circle.fill")
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(TvActionButtonStyle(variant: .primary))
                .disabled(vm.isLoading)
            }

            Button {
                Task { await vm.startQrDeviceAuth(deviceName: "Apple TV") }
            } label: {
                Label(
                    hb.oidcEnabled
                        ? "Sign In with Phone QR / \(hb.oidcProvider ?? "OIDC") (Recommended)"
                        : "Sign In with Phone QR Code (Recommended)",
                    systemImage: "qrcode"
                )
                .frame(maxWidth: .infinity)
            }
            .buttonStyle(.borderedProminent)
            .disabled(vm.isLoading)

            if hb.userpassEnabled {
                Divider()
                Text("Or Sign In with Username & Password")
                    .font(.callout.bold())
                    .foregroundStyle(palette.textSecondary)

                TextField("Username", text: $vm.username)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                SecureField("Password", text: $vm.password)

                Button {
                    Task { await vm.signInWithPassword() }
                } label: {
                    if vm.isLoading { ProgressView() }
                    else { Text("Sign In").frame(maxWidth: .infinity) }
                }
                .buttonStyle(TvActionButtonStyle(variant: .secondary))
                .disabled(vm.isLoading)
            }
        }
    }

    private func qrStep(_ info: DeviceAuthInitInfo) -> some View {
        HStack(spacing: 40) {
            if let qrImage = generateQRCode(from: info.verificationUrl) {
                Image(uiImage: qrImage)
                    .interpolation(.none)
                    .resizable()
                    .scaledToFit()
                    .frame(width: 280, height: 280)
                    .padding(18)
                    .background(Color.white)
                    .clipShape(RoundedRectangle(cornerRadius: 20))
            }

            VStack(alignment: .leading, spacing: 18) {
                Text("Scan with Your Phone")
                    .font(.title3.bold())
                    .foregroundStyle(palette.textPrimary)
                Text("Point your iPhone camera at this QR code to approve Apple TV.")
                    .font(.callout)
                    .foregroundStyle(palette.textSecondary)
                VStack(alignment: .leading, spacing: 4) {
                    Text("PAIRING CODE").font(.caption).foregroundStyle(palette.textSecondary)
                    Text(info.userCode)
                        .font(.system(size: 40, weight: .bold, design: .monospaced))
                        .foregroundStyle(palette.romm200)
                }
                if let status = vm.qrStatusMessage {
                    HStack(spacing: 10) {
                        ProgressView()
                        Text(status).font(.caption).foregroundStyle(palette.textSecondary)
                    }
                }
                Button("Back") { vm.cancelQrLogin() }
            }
        }
    }

    private func generateQRCode(from string: String) -> UIImage? {
        let context = CIContext()
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(string.utf8)
        filter.correctionLevel = "M"
        guard let output = filter.outputImage else { return nil }
        let scaled = output.transformed(by: CGAffineTransform(scaleX: 10, y: 10))
        guard let cg = context.createCGImage(scaled, from: scaled.extent) else { return nil }
        return UIImage(cgImage: cg)
    }
}
