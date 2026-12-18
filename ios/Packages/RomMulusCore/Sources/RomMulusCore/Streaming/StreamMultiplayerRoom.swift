import Foundation

/// Online, input-eligible participant reported by romm-broker `state_update` frames
/// (1:1 parity with Android `StreamMultiplayerRoom.kt`, including romm-broker >= 0.16 multi-slot ports).
public struct StreamRoomParticipant: Identifiable, Equatable, Sendable {
    public var id: String { publicId }
    public let publicId: String
    public let username: String
    public let permission: String
    public let online: Bool
    public let slots: [Int]

    public var isHost: Bool { permission == "controller" }
    public var isWaiting: Bool { slots.isEmpty }
    public func holdsPort(_ port: Int) -> Bool { slots.contains(port) }

    public init(publicId: String, username: String, permission: String, online: Bool, slots: [Int]) {
        self.publicId = publicId
        self.username = username
        self.permission = permission
        self.online = online
        self.slots = slots
    }
}

public enum StreamMultiplayerRoom {

    /// Document-start JS hook capturing Webstation's `ws/room` socket and forwarding
    /// `state_update` participant lists via `window.webkit.messageHandlers.rommMultiplayer.postMessage(...)`.
    public static let roomHookJS: String = """
    (function() {
      if (window !== window.top || window.__rommRoomHookInstalled) return;
      window.__rommRoomHookInstalled = true;
      window.__rommRoomSocket = null;
      window.__rommRoomViewers = [];

      function handleRoomJson(raw) {
        if (typeof raw !== 'string') return;
        try {
          var d = JSON.parse(raw);
          if (d && d.type === 'state_update' && Array.isArray(d.viewers)) {
            window.__rommRoomViewers = d.viewers;
            if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.rommMultiplayer) {
              window.webkit.messageHandlers.rommMultiplayer.postMessage(JSON.stringify(d.viewers));
            }
          }
        } catch (e) {}
      }

      function sendRoomPayload(payload) {
        var sock = window.__rommRoomSocket;
        if (!sock || !sock.target) return false;
        try {
          if (sock.kind === 'worker') {
            sock.target.postMessage({ type: 'send', data: payload });
            return true;
          }
          if (sock.kind === 'ws' && sock.target.readyState === 1) {
            sock.target.send(payload);
            return true;
          }
        } catch (e) {}
        return false;
      }

      if (typeof Worker !== 'undefined' && Worker.prototype && Worker.prototype.postMessage) {
        var origWorkerPost = Worker.prototype.postMessage;
        Worker.prototype.postMessage = function(msg) {
          try {
            if (msg && msg.type === 'open' && typeof msg.url === 'string' && msg.url.indexOf('/ws/room') !== -1) {
              if (!this.__rommHooked) {
                this.__rommHooked = true;
                window.__rommRoomSocket = { kind: 'worker', target: this };
                this.addEventListener('message', function(ev) {
                  var payload = ev && ev.data;
                  if (payload && payload.type === 'message' && typeof payload.data === 'string') {
                    handleRoomJson(payload.data);
                  }
                });
              }
            }
          } catch (e) {}
          return origWorkerPost.apply(this, arguments);
        };
      }

      if (typeof WebSocket !== 'undefined') {
        var OrigWS = window.WebSocket;
        function WrappedWS(url, protocols) {
          var ws = arguments.length > 1 ? new OrigWS(url, protocols) : new OrigWS(url);
          try {
            if (String(url).indexOf('/ws/room') !== -1) {
              window.__rommRoomSocket = { kind: 'ws', target: ws };
              ws.addEventListener('message', function(ev) {
                if (ev && typeof ev.data === 'string') {
                  handleRoomJson(ev.data);
                }
              });
            }
          } catch (e) {}
          return ws;
        }
        WrappedWS.prototype = OrigWS.prototype;
        WrappedWS.CONNECTING = OrigWS.CONNECTING;
        WrappedWS.OPEN = OrigWS.OPEN;
        WrappedWS.CLOSING = OrigWS.CLOSING;
        WrappedWS.CLOSED = OrigWS.CLOSED;
        window.WebSocket = WrappedWS;
      }

      window.__rommAssignSlot = function(viewerPublicId, slot) {
        if (!viewerPublicId) return false;
        var payload = JSON.stringify({
          action: 'assign_slot',
          viewer_public_id: String(viewerPublicId),
          slot: (slot === null || slot === undefined) ? null : Number(slot)
        });
        return sendRoomPayload(payload);
      };

      window.__rommReleaseSlot = function(slot) {
        var n = Number(slot);
        if (!isFinite(n) || Math.floor(n) !== n || n < 1 || n > 4) return false;
        return sendRoomPayload(JSON.stringify({ action: 'release_slot', slot: n }));
      };
    })();
    """

    public static func assignSlotJS(publicId: String, slot: Int?) -> String {
        let escaped = publicId.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "'", with: "\\'")
        let slotArg = slot.map(String.init) ?? "null"
        return "window.__rommAssignSlot && window.__rommAssignSlot('\(escaped)', \(slotArg));"
    }

    public static func releaseSlotJS(slot: Int) -> String {
        "window.__rommReleaseSlot && window.__rommReleaseSlot(\(slot));"
    }

    /// Frees a single port from `holder`, using `release_slot` when the seat holds multiple
    /// slots (romm-broker >= 0.16) and falling back to `assign_slot(..., null)` for single-slot
    /// seats to stay compatible with older servers.
    public static func unassignPortJS(holder: StreamRoomParticipant, port: Int) -> String {
        if holder.slots.count > 1 {
            return releaseSlotJS(slot: port)
        }
        return assignSlotJS(publicId: holder.publicId, slot: nil)
    }

    /// Computes which ports in `1...controllerCount` (capped at 4) are missing on `host` and not
    /// currently held by another participant, returning `(missingPorts, script)` to claim them.
    public static func assignHostLocalPortsJS(
        host: StreamRoomParticipant,
        controllerCount: Int,
        participants: [StreamRoomParticipant] = []
    ) -> (missing: [Int], script: String) {
        let count = min(4, max(1, controllerCount))
        let claimedByOthers = Set(
            participants
                .filter { $0.publicId != host.publicId }
                .flatMap(\.slots)
        )
        let missing = (1...count).filter { !host.holdsPort($0) && !claimedByOthers.contains($0) }
        let script = missing.map { assignSlotJS(publicId: host.publicId, slot: $0) }.joined(separator: "\n")
        return (missing, script)
    }

    public static func parseParticipants(_ json: String) -> [StreamRoomParticipant] {
        guard let data = json.data(using: .utf8),
              let rawArray = try? JSONSerialization.jsonObject(with: data) as? [[String: Any]] else {
            return []
        }
        return rawArray.compactMap { item in
            let publicId = (item["publicId"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            let online = (item["online"] as? Bool) ?? false
            let permission = (item["permission"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? "participant"
            guard !publicId.isEmpty, online, permission != "readonly" else { return nil }
            let username = (item["username"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? "Player"

            var slots: [Int] = []
            if let single = item["slot"] as? Int, (1...4).contains(single) {
                slots = [single]
            } else if let list = item["slot"] as? [Int] {
                slots = Array(Set(list.filter { (1...4).contains($0) })).sorted()
            } else if let anyList = item["slot"] as? [Any] {
                let ints = anyList.compactMap { ($0 as? NSNumber)?.intValue }.filter { (1...4).contains($0) }
                slots = Array(Set(ints)).sorted()
            }

            return StreamRoomParticipant(
                publicId: publicId,
                username: username,
                permission: permission,
                online: online,
                slots: slots
            )
        }
    }
}
