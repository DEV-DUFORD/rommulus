import SwiftUI
import CoreImage.CIFilterBuiltins
import RomMulusCore

struct OnboardingView: View {
    @StateObject private var vm: OnboardingViewModel
    @Environment(\.rommPalette) private var palette
    @Environment(\.openURL) private var openURL

    init(container: AppContainer) {
        _vm = StateObject(wrappedValue: OnboardingViewModel(container: container))
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollView {
                VStack(spacing: 24) {
                    headerLogo
                    cardContent
                }
                .padding(24)
                .frame(maxWidth: 480)
                .frame(maxWidth: .infinity)
            }
        }
    }

    private var headerLogo: some View {
        VStack(spacing: 10) {
            ZStack {
                Circle()
                    .fill(palette.romm600.opacity(0.45))
                    .frame(width: 84, height: 84)
                Image(systemName: "gamecontroller.fill")
                    .font(.system(size: 40))
                    .foregroundStyle(palette.romm200)
            }
            Text("RomMulus")
                .font(.system(size: 34, weight: .bold, design: .rounded))
                .foregroundStyle(palette.textPrimary)
            Text("Your self-hosted RomM library on iPhone & iPad")
                .font(.subheadline)
                .foregroundStyle(palette.textSecondary)
                .multilineTextAlignment(.center)
        }
        .padding(.top, 28)
    }

    @ViewBuilder
    private var cardContent: some View {
        VStack(alignment: .leading, spacing: 18) {
            switch vm.step {
            case .enterServer:
                serverStep
            case .chooseAuthMethod(let hb):
                authMethodStep(heartbeat: hb)
            case .qrLogin(let info):
                qrStep(info: info)
            }

            if let error = vm.errorMessage {
                HStack(alignment: .top, spacing: 8) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .foregroundStyle(.red)
                    Text(error)
                        .font(.footnote)
                        .foregroundStyle(.red)
                }
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.red.opacity(0.12))
                .clipShape(RoundedRectangle(cornerRadius: 10))
            }
        }
        .padding(20)
        .background(palette.cardSurface)
        .overlay(
            RoundedRectangle(cornerRadius: 18)
                .stroke(palette.cardBorder, lineWidth: 1)
        )
        .clipShape(RoundedRectangle(cornerRadius: 18))
    }

    private var serverStep: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("Connect to RomM Server")
                .font(.title3.bold())
                .foregroundStyle(palette.textPrimary)

            Text("Enter your self-hosted RomM server address. HTTPS is used by default; plain HTTP is permitted for local LAN servers only.")
                .font(.footnote)
                .foregroundStyle(palette.textSecondary)

            TextField("https://romm.example.com", text: $vm.serverInput)
                .textInputAutocapitalization(.never)
                .autocorrectionDisabled()
                .keyboardType(.URL)
                .submitLabel(.go)
                .onSubmit { Task { await vm.probeServer() } }
                .padding(12)
                .background(palette.nightLo.opacity(0.7))
                .overlay(RoundedRectangle(cornerRadius: 10).stroke(palette.romm500.opacity(0.5), lineWidth: 1))
                .clipShape(RoundedRectangle(cornerRadius: 10))
                .foregroundStyle(palette.textPrimary)
                .accessibilityIdentifier("server_url_field")

            Button {
                Task { await vm.probeServer() }
            } label: {
                HStack {
                    if vm.isLoading {
                        ProgressView().tint(.white)
                    } else {
                        Text("Continue").fontWeight(.semibold)
                    }
                }
                .frame(maxWidth: .infinity)
                .padding(.vertical, 12)
            }
            .buttonStyle(.borderedProminent)
            .tint(palette.romm500)
            .disabled(vm.isLoading)
            .accessibilityIdentifier("connect_server_button")
        }
    }

    private func authMethodStep(heartbeat: HeartbeatResponse) -> some View {
        VStack(alignment: .leading, spacing: 16) {
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Text(vm.normalizedOrigin)
                        .font(.headline)
                        .foregroundStyle(palette.textPrimary)
                    if let ver = heartbeat.version {
                        Text("RomM v\(ver)")
                            .font(.caption)
                            .foregroundStyle(palette.romm300)
                    }
                }
                Spacer()
                Button("Change") { vm.goBackToServer() }
                    .font(.footnote.weight(.semibold))
            }

            if vm.privateLanHttpWarning {
                HStack(alignment: .top, spacing: 8) {
                    Image(systemName: "lock.open.trianglebadge.exclamationmark")
                        .foregroundStyle(.orange)
                    Text("Connecting over unencrypted HTTP on your local network. Use HTTPS when accessing RomM outside your LAN.")
                        .font(.caption)
                        .foregroundStyle(.orange)
                }
                .padding(10)
                .background(Color.orange.opacity(0.14))
                .clipShape(RoundedRectangle(cornerRadius: 10))
            }

            if vm.kioskModeAvailable {
                Button {
                    Task { await vm.continueInKioskMode() }
                } label: {
                    Label("Continue Without Sign-In (Public Demo)", systemImage: "play.circle.fill")
                        .fontWeight(.semibold)
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 12)
                }
                .buttonStyle(.borderedProminent)
                .tint(palette.romm500)
                .disabled(vm.isLoading)
            }

            // QR / OIDC Device Code sign-in (RomM 5.1+)
            Button {
                Task { await vm.startQrDeviceAuth(deviceName: UIDevice.current.name) }
            } label: {
                Label(
                    heartbeat.oidcEnabled
                        ? "Sign in with Browser / \(heartbeat.oidcProvider ?? "OIDC") QR"
                        : "Sign in with QR / Browser Approval",
                    systemImage: "qrcode"
                )
                .fontWeight(.semibold)
                .frame(maxWidth: .infinity)
                .padding(.vertical, 10)
            }
            .buttonStyle(.bordered)
            .tint(palette.romm400)
            .disabled(vm.isLoading)

            if heartbeat.userpassEnabled {
                Divider().overlay(palette.cardBorder)

                Text("Username & Password")
                    .font(.subheadline.weight(.semibold))
                    .foregroundStyle(palette.textPrimary)

                TextField("Username", text: $vm.username)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                    .textContentType(.username)
                    .padding(12)
                    .background(palette.nightLo.opacity(0.7))
                    .overlay(RoundedRectangle(cornerRadius: 10).stroke(palette.romm500.opacity(0.4), lineWidth: 1))
                    .clipShape(RoundedRectangle(cornerRadius: 10))
                    .foregroundStyle(palette.textPrimary)
                    .accessibilityIdentifier("username_field")

                SecureField("Password", text: $vm.password)
                    .textContentType(.password)
                    .submitLabel(.go)
                    .onSubmit { Task { await vm.signInWithPassword() } }
                    .padding(12)
                    .background(palette.nightLo.opacity(0.7))
                    .overlay(RoundedRectangle(cornerRadius: 10).stroke(palette.romm500.opacity(0.4), lineWidth: 1))
                    .clipShape(RoundedRectangle(cornerRadius: 10))
                    .foregroundStyle(palette.textPrimary)
                    .accessibilityIdentifier("password_field")

                Button {
                    Task { await vm.signInWithPassword() }
                } label: {
                    HStack {
                        if vm.isLoading {
                            ProgressView().tint(.white)
                        } else {
                            Text("Sign In").fontWeight(.semibold)
                        }
                    }
                    .frame(maxWidth: .infinity)
                    .padding(.vertical, 12)
                }
                .buttonStyle(.borderedProminent)
                .tint(palette.romm500)
                .disabled(vm.isLoading)
                .accessibilityIdentifier("sign_in_button")
            }
        }
    }

    private func qrStep(info: DeviceAuthInitInfo) -> some View {
        VStack(spacing: 16) {
            Text("Approve This Device")
                .font(.title3.bold())
                .foregroundStyle(palette.textPrimary)

            if let qrImage = generateQRCode(from: info.verificationUrl) {
                Image(uiImage: qrImage)
                    .interpolation(.none)
                    .resizable()
                    .scaledToFit()
                    .frame(width: 200, height: 200)
                    .padding(12)
                    .background(Color.white)
                    .clipShape(RoundedRectangle(cornerRadius: 14))
            }

            VStack(spacing: 4) {
                Text("Pairing Code")
                    .font(.caption)
                    .foregroundStyle(palette.textSecondary)
                Text(info.userCode)
                    .font(.system(.title2, design: .monospaced).bold())
                    .foregroundStyle(palette.romm200)
            }

            if let url = URL(string: info.verificationUrl) {
                Button {
                    openURL(url)
                } label: {
                    Label("Open in Browser", systemImage: "safari.fill")
                        .fontWeight(.semibold)
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 10)
                }
                .buttonStyle(.borderedProminent)
                .tint(palette.romm500)
            }

            if let status = vm.qrStatusMessage {
                HStack(spacing: 8) {
                    ProgressView().tint(palette.romm400)
                    Text(status)
                        .font(.caption)
                        .foregroundStyle(palette.textSecondary)
                }
            }

            Button("Cancel", role: .cancel) {
                vm.cancelQrLogin()
            }
            .font(.footnote)
        }
        .frame(maxWidth: .infinity)
    }

    private func generateQRCode(from string: String) -> UIImage? {
        let context = CIContext()
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(string.utf8)
        filter.correctionLevel = "M"
        guard let output = filter.outputImage else { return nil }
        let scaled = output.transformed(by: CGAffineTransform(scaleX: 8, y: 8))
        guard let cg = context.createCGImage(scaled, from: scaled.extent) else { return nil }
        return UIImage(cgImage: cg)
    }
}
