"use client";

import { useEffect, useId, useState } from "react";

type Props = {
  onScan: (value: string) => void;
  onError?: (message: string) => void;
};

export default function EmployeeQrScanner({ onScan, onError }: Props) {
  const elementId = `asmox-employee-qr-${useId().replace(/:/g, "")}`;
  const [starting, setStarting] = useState(true);

  useEffect(() => {
    let scanner: any = null;
    let scanLocked = false;
    let cancelled = false;

    void import("html5-qrcode").then(async ({ Html5Qrcode }) => {
      if (cancelled) return;
      const activeScanner = new Html5Qrcode(elementId);
      scanner = activeScanner;
      try {
        await activeScanner.start(
          { facingMode: "environment" },
          { fps: 10, qrbox: { width: 240, height: 240 }, aspectRatio: 1 },
          (decodedText: string) => {
            if (!cancelled && !scanLocked) {
              scanLocked = true;
              void activeScanner.stop().catch(() => undefined).finally(() => onScan(decodedText));
            }
          },
          () => undefined
        );
        if (!cancelled) setStarting(false);
      } catch {
        if (!cancelled) {
          setStarting(false);
          onError?.("Kameraga ruxsat berilmadi. Brauzer sozlamalarida kamerani yoqing.");
        }
      }
    }).catch(() => {
      if (!cancelled) {
        setStarting(false);
        onError?.("QR skaner moduli yuklanmadi. Sahifani yangilab ko‘ring.");
      }
    });

    return () => {
      cancelled = true;
      if (scanner) {
        void scanner.stop().catch(() => undefined).finally(() => {
          try { scanner?.clear(); } catch { /* scanner already released */ }
        });
      }
    };
  }, [elementId, onScan, onError]);

  return (
    <div className="employee-qr-scanner">
      <div id={elementId} />
      {starting && <p className="muted">Kamera ishga tushirilmoqda…</p>}
      <p className="muted">Qorovul ekranidagi QR-kodni kamera ramkasiga to‘g‘rilang.</p>
    </div>
  );
}
