// Explicit CPU entry points from the owning web runner. Browser permission
// activation stays in the hardware/browser lane. Never glob-execute test files:
// the tree also contains fixture generators, downloads and destructive mutants.
export const webCPUStages = [
  {
    "id": "pluginNavigationCPU",
    "module": "./plugin-navigation.mjs",
    "exportName": "pluginNavigationChecks"
  },
  {
    "id": "hashSaveStreamingCPU",
    "module": "./hash-save-streaming.mjs",
    "exportName": "hashSaveStreamingChecks"
  },
  {
    "id": "numericDisplayCPU",
    "module": "./numeric-display.mjs",
    "exportName": "numericDisplayChecks"
  },
  {
    "id": "sceneCreateNameCPU",
    "module": "./scene-create-name.mjs",
    "exportName": "sceneCreateNameCPUChecks"
  },
  {
    "id": "textureDndSourceContract",
    "module": "./texture-dnd-source-contract.mjs",
    "exportName": "textureDndSourceContractChecks"
  },
  {
    "id": "textureSlotDragCPU",
    "module": "./texture-slot-drag.mjs",
    "exportName": "textureSlotDragChecks"
  },
  {
    "id": "pluginIconAlignmentCPU",
    "module": "./plugin-icon-alignment.mjs",
    "exportName": "pluginIconAlignmentChecks"
  },
  {
    "id": "iconRasterContractCPU",
    "module": "./icon-raster-contract.mjs",
    "exportName": "iconRasterContractCPUChecks"
  },
  {
    "id": "splineDepthCPU",
    "module": "./spline-depth.mjs",
    "exportName": "splineDepthChecks"
  },
  {
    "id": "polygonLineMaskCPU",
    "module": "./polygon-line-mask-contract.mjs",
    "exportName": "polygonLineMaskContractChecks"
  },
  {
    "id": "cameraRelativeDepthCPU",
    "module": "./camera-relative-depth.mjs",
    "exportName": "cameraRelativeDepthChecks"
  },
  {
    "id": "splineShaderSourceContractCPU",
    "module": "./spline-shader-source-contract.mjs",
    "exportName": "splineShaderSourceContractChecks"
  },
  {
    "id": "splinePaletteCPU",
    "module": "./spline-palette.mjs",
    "exportName": "splinePaletteCPUChecks"
  },
  {
    "id": "instancePolygonCageCPU",
    "module": "./instance-polygon-cage.mjs",
    "exportName": "instancePolygonCageChecks"
  },
  {
    "id": "viewportConnectedRouting",
    "module": "./viewport-connected-routing.mjs",
    "exportName": "viewportConnectedRoutingChecks"
  },
  {
    "id": "selectionBoundsFlashCPU",
    "module": "./selection-bounds-flash.mjs",
    "exportName": "selectionBoundsFlashChecks"
  },
  {
    "id": "objectMarqueeCPU",
    "module": "./object-marquee.mjs",
    "exportName": "objectMarqueeChecks"
  },
  {
    "id": "perspectiveClippingCPU",
    "module": "./perspective-clipping.mjs",
    "exportName": "perspectiveClippingChecks"
  },
  {
    "id": "fileHostConcurrency",
    "module": "./file-host-concurrency.mjs",
    "exportName": "fileHostConcurrencyChecks"
  },
  {
    "id": "filePermissionCPU",
    "module": "./file-permission.mjs",
    "exportName": "filePermissionChecks"
  },
  {
    "id": "recentFilesCPU",
    "module": "./recent-files.mjs",
    "exportName": "recentFileChecks"
  },
  {
    "id": "fileHostIdle",
    "module": "./file-host-idle.mjs",
    "exportName": "fileHostIdleChecks"
  },
  {
    "id": "fileHostCPU",
    "module": "./file-host.mjs",
    "exportName": "fileHostChecks"
  },
  {
    "id": "fileBridgeCPU",
    "module": "./file-bridge.mjs",
    "exportName": "fileBridgeCPUChecks"
  },
  {
    "id": "instanceSplineCPU",
    "module": "./instance-spline-sources.mjs",
    "exportName": "instanceSplineCPUChecks"
  },
  {
    "id": "cameraHashCoordinates",
    "module": "./camera-hash-coordinates.mjs",
    "exportName": "cameraHashCoordinateChecks"
  },
  {
    "id": "livePreviewWorkCPU",
    "module": "./live-preview-work.mjs",
    "exportName": "livePreviewWorkChecks"
  },
  {
    "id": "atomicMaterialReadinessCPU",
    "module": "../plugins/atomic/tests/material-readiness.mjs",
    "exportName": "atomicMaterialReadinessChecks"
  },
  {
    "id": "atomicDisplayBoundsCPU",
    "module": "../plugins/atomic/tests/display-bounds.mjs",
    "exportName": "atomicDisplayBoundsChecks"
  },
  {
    "id": "aiCollaborationCPU",
    "module": "./ai-collaboration.mjs",
    "exportName": "collaborationChecks"
  },
  {
    "id": "morphInputSettlement",
    "module": "./morph-input-settlement.mjs",
    "exportName": "morphInputSettlementChecks"
  },
  {
    "id": "hashParentMembership",
    "module": "./hash-parent-membership.mjs",
    "exportName": "hashParentMembershipChecks"
  },
  {
    "id": "cornerScreenshotContractCPU",
    "module": "./corner-screenshot-contract.mjs",
    "exportName": "cornerScreenshotContractChecks"
  },
  {
    "id": "diagnosticPixelsContractCPU",
    "module": "./diagnostic-pixels-contract.mjs",
    "exportName": "diagnosticPixelsContractChecks"
  },
  {
    "id": "splineCornerEvidenceCPU",
    "module": "./spline-corner-evidence-contract.mjs",
    "exportName": "splineCornerEvidenceContractChecks"
  },
  {
    "id": "animationTransactionCPU",
    "module": "./animation-transaction.mjs",
    "exportName": "animationTransactionChecks"
  },
  {
    "id": "booleanKernelCPU",
    "module": "./boolean-kernel.mjs",
    "exportName": "booleanKernelChecks"
  },
  {
    "id": "motionPathPerspectiveCPU",
    "module": "./motion-path-perspective.mjs",
    "exportName": "motionPathPerspectiveChecks"
  },
  {
    "id": "cameraAnimationNavigation",
    "module": "./camera-animation-navigation.mjs",
    "exportName": "cameraAnimationNavigationChecks"
  },
  {
    "id": "cameraViewState",
    "module": "./camera-view-state.mjs",
    "exportName": "cameraViewStateChecks"
  },
  {
    "id": "authoringStampCPU",
    "module": "./authoring-stamp.mjs",
    "exportName": "authoringStampCPUChecks"
  },
  {
    "id": "syntax",
    "module": "./syntax.mjs",
    "exportName": "syntax"
  },
  {
    "id": "simd",
    "module": "./simd.mjs",
    "exportName": "simdChecks"
  }
];
