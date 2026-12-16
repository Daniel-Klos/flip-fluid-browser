export type SimModule = {
  _setStop(v: number): void;
  _getStop(): number;
  _requestStep(): void;
  _setVorticityStrength(v: number): void;
  _getVorticityStrength(): number;
  _setSurfaceTension(v: number): void;
  _getSurfaceTension(): number;
  _setFlipRatio(v: number): void;
  _getFlipRatio(): number;
  _setApicRatio(v: number): void;
  _getApicRatio(): number;
  _setGravityX(v: number): void;
  _getGravityX(): number;
  _setGravityY(v: number): void;
  _getGravityY(): number;
  _setFireActive(v: number): void;
  _getFireActive(): number;
  _setRenderMode(m: number): void;
  _getRenderMode(): number;
  _setActiveObject(o: number): void;
  _getActiveObject(): number;
  _setBrushSize(v: number): void;
  _getBrushSize(): number;
  _setForceStrength(v: number): void;
  _getForceStrength(): number;
  _setColorOverlap(v: number): void;
  _getColorOverlap(): number;
  _setRadiusMul(v: number): void;
  _getRadiusMul(): number;
  _setSmoothRendering(on: number): void;
  _getSmoothRendering(): number;
  _setRenderParam(id: number, v: number): void;
  _getRenderParam(id: number): number;
  _setTimingOverlay(on: number): void;
  _getTimingOverlay(): number;
  _setGpuTiming(on: number): void;
  _getGpuTiming(): number;
};

declare global {
  interface Window {
    createSim?: (opts: object) => Promise<SimModule>;
  }
}