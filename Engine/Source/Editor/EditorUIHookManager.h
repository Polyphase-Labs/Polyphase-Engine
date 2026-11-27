#pragma once

/**
 * @file EditorUIHookManager.h
 * @brief Manages registered UI hooks from plugins and Lua scripts.
 *
 * This entire file is wrapped in #if EDITOR to ensure editor code
 * does not leak into game builds.
 */

#if EDITOR

#include "Plugins/EditorUIHooks.h"
#include "Packaging/BuildTargetRegistry.h"

#include <string>
#include <vector>
#include <unordered_map>
#include <functional>

/**
 * @brief Registered menu item.
 */
struct RegisteredMenuItem
{
    HookId mHookId;
    std::string mMenuPath;
    std::string mItemPath;
    MenuCallback mCallback;
    void* mUserData;
    std::string mShortcut;
    bool mIsSeparator = false;
};

/**
 * @brief Registered custom window.
 */
struct RegisteredWindow
{
    HookId mHookId;
    std::string mWindowName;
    std::string mWindowId;
    WindowDrawCallback mDrawFunc;
    void* mUserData;
    bool mIsOpen = false;
};

/**
 * @brief Registered custom inspector.
 */
struct RegisteredInspector
{
    HookId mHookId;
    std::string mNodeTypeName;
    InspectorDrawCallback mDrawFunc;
    void* mUserData;
};

/**
 * @brief Registered context menu item.
 */
struct RegisteredContextItem
{
    HookId mHookId;
    std::string mItemPath;
    std::string mAssetTypeFilter;  // Empty for node context, or asset type for asset context
    MenuCallback mCallback;
    void* mUserData;
    bool mIsNodeContext;  // true for node context, false for asset context
};

/**
 * @brief Registered event callback (generic, no extra params).
 */
struct RegisteredEventCallback
{
    HookId mHookId;
    EventCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered string event callback.
 */
struct RegisteredStringEventCallback
{
    HookId mHookId;
    StringEventCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered platform event callback.
 */
struct RegisteredPlatformEventCallback
{
    HookId mHookId;
    PlatformEventCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered package finished callback.
 */
struct RegisteredPackageFinishedCallback
{
    HookId mHookId;
    PackageFinishedCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered play mode callback.
 */
struct RegisteredPlayModeCallback
{
    HookId mHookId;
    PlayModeCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered top-level menu.
 */
struct RegisteredTopLevelMenu
{
    HookId mHookId;
    std::string mMenuName;
    TopLevelMenuDrawCallback mDrawFunc;
    void* mUserData;
    // Position of this menu in the main menu bar:
    //   -1 = append after all menus (legacy default)
    //    0 = after File
    //    1 = after Edit
    //    2 = after View
    //    3 = after World
    //    4 = after Tools (formerly "Developer" — same integer for compatibility)
    //    5 = legacy "after Addons" — top-level Addons menu was folded into
    //        Tools > Addons; addons registered against 5 now render between
    //        Tools and Help (the slot the Addons menu used to occupy).
    //    6 = legacy "after Extra"  — top-level Extra menu was removed; addons
    //        registered against 6 also render between Tools and Help.
    int32_t mPosition = -1;
};

/**
 * @brief Registered toolbar item.
 */
struct RegisteredToolbarItem
{
    HookId mHookId;
    std::string mItemName;
    ToolbarDrawCallback mDrawFunc;
    void* mUserData;
};

/**
 * @brief Registered menu item with validation.
 */
struct RegisteredMenuItemEx
{
    HookId mHookId;
    std::string mMenuPath;
    std::string mItemPath;
    MenuCallback mCallback;
    void* mUserData;
    std::string mShortcut;
    MenuValidationCallback mValidateFunc;
};

/**
 * @brief Registered node menu extension.
 */
struct RegisteredNodeMenuItems
{
    HookId mHookId;
    std::string mCategory;
    MenuSectionDrawCallback mDrawFunc;
    void* mUserData;
};

/**
 * @brief Single declarative entry for the "Add Node" submenu.
 *
 * Companion to the callback-driven RegisteredNodeMenuItems. mPath supports
 * slash-separated nesting inside mCategory; because the label is known up
 * front these entries are enumerable by the Add Node search box.
 */
struct RegisteredNodeMenuItem
{
    HookId mHookId;
    std::string mCategory;
    std::string mPath;
    NodeMenuItemCallback mCallback;
    void* mUserData;
};

/**
 * @brief One menu item observed while probing a draw-callback Add Node
 *        section (AddNodeMenuItems). Captured by the ImGui item-info hook so
 *        the Add Node search can list and activate items the editor never
 *        sees by name.
 */
struct CapturedNodeMenuItem
{
    unsigned int mImGuiId;
    std::string mLabel;
    std::string mCategory;
    int32_t mCallbackIndex;
};

/**
 * @brief Registered create asset menu extension.
 */
struct RegisteredCreateAssetItems
{
    HookId mHookId;
    MenuSectionDrawCallback mDrawFunc;
    void* mUserData;
};

/**
 * @brief Single declarative entry for the "Create Asset" submenu.
 *
 * Companion to the callback-driven RegisteredCreateAssetItems. mPath supports
 * slash-separated nesting (e.g. "WorldStream/World Sector"); the dispatcher
 * walks the path, building nested ImGui::BeginMenu / EndMenu and placing the
 * MenuItem at the leaf.
 */
struct RegisteredCreateAssetItem
{
    HookId mHookId;
    std::string mPath;
    MenuCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered spawn menu extension.
 */
struct RegisteredSpawnItems
{
    HookId mHookId;
    MenuSectionDrawCallback mDrawFunc;
    void* mUserData;
};

/**
 * @brief Registered custom scene type for the "New Scene" dialog.
 */
struct RegisteredSceneType
{
    HookId mHookId;
    std::string mTypeName;
    SceneCreationCallback mCreateFunc;
    void* mUserData;
};

/**
 * @brief Registered viewport context menu item.
 */
struct RegisteredViewportContextItem
{
    HookId mHookId;
    std::string mItemPath;
    MenuCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered viewport overlay.
 */
struct RegisteredViewportOverlay
{
    HookId mHookId;
    std::string mOverlayName;
    ViewportOverlayCallback mDrawFunc;
    void* mUserData;
};

/**
 * @brief Registered OS file-drop handler (Batch 14).
 *
 * Fired each frame the engine drains a non-empty list of OS-dropped file
 * paths from `SYS_DrainDroppedFiles`. The callback returns true to claim
 * the drop (so the built-in import modal can be suppressed). Each
 * `HookId` may register at most one handler — the impl replaces on
 * re-register and `RemoveAllHooks` strips it.
 */
struct RegisteredFileDropHandler
{
    HookId mHookId;
    EditorUIHooks::FileDropCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered addon-contributed viewport mode (Batch 15).
 *
 * Appears in the top-of-editor mode dropdown after the built-in entries.
 * Activation transitions are owned by EditorState (it stores the active
 * mode id and routes click events). The manager owns the registration list
 * + lifecycle dispatch.
 */
struct RegisteredViewportMode
{
    HookId mHookId;
    std::string mModeId;        // stable id used for selection routing + replace-on-register
    std::string mDisplayName;   // dropdown label
    int32_t mSortOrder = 0;
    EditorUIHooks::ViewportModeCanActivateCallback mCanActivate = nullptr;
    EditorUIHooks::ViewportModeActivateCallback mOnActivate = nullptr;
    EditorUIHooks::ViewportModeDeactivateCallback mOnDeactivate = nullptr;
    EditorUIHooks::ViewportModeTickCallback mTick = nullptr;
    EditorUIHooks::ViewportModeDrawPanelCallback mDrawPanel = nullptr;
    void* mUserData = nullptr;
};

/**
 * @brief Registered preferences panel.
 */
struct RegisteredPreferencesPanel
{
    HookId mHookId;
    std::string mPanelName;
    std::string mPanelCategory;
    PreferencesPanelDrawCallback mDrawFunc;
    PreferencesLoadCallback mLoadFunc;
    PreferencesSaveCallback mSaveFunc;
    void* mUserData;
};

/**
 * @brief Registered keyboard shortcut.
 */
struct RegisteredShortcut
{
    HookId mHookId;
    std::string mShortcutId;
    std::string mDisplayName;
    std::string mDefaultBinding;
    ShortcutCallback mCallback;
    void* mUserData;
    // Parsed key info
    bool mCtrl = false;
    bool mShift = false;
    bool mAlt = false;
    int32_t mKeyCode = -1;
};

/**
 * @brief Registered property drawer.
 */
struct RegisteredPropertyDrawer
{
    HookId mHookId;
    std::string mPropertyTypeName;
    PropertyDrawCallback mDrawFunc;
    void* mUserData;
};

/**
 * @brief Registered hierarchy item GUI overlay.
 */
struct RegisteredHierarchyItemGUI
{
    HookId mHookId;
    HierarchyItemGUICallback mDrawFunc;
    void* mUserData;
};

/**
 * @brief Registered asset browser item GUI overlay.
 */
struct RegisteredAssetItemGUI
{
    HookId mHookId;
    AssetItemGUICallback mDrawFunc;
    void* mUserData;
};

/**
 * @brief Registered hierarchy changed callback.
 */
struct RegisteredHierarchyChangedCallback
{
    HookId mHookId;
    HierarchyChangedCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered simple context menu item (used by scene tabs, debug log, import, addons menus).
 */
struct RegisteredSimpleContextItem
{
    HookId mHookId;
    std::string mItemPath;
    MenuCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered Game Preview resolution preset.
 */
struct RegisteredGamePreviewResolution
{
    HookId mHookId;
    std::string mName;
    uint32_t mWidth;
    uint32_t mHeight;
};

/**
 * @brief Registered play target.
 */
struct RegisteredPlayTarget
{
    HookId mHookId;
    std::string mTargetName;
    std::string mIconText;
    PlayTargetCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered drag-drop handler.
 */
struct RegisteredDragDropHandler
{
    HookId mHookId;
    std::string mTargetArea;
    DragDropHandlerCallback mHandler;
    void* mUserData;
};

/**
 * @brief Registered asset importer.
 */
struct RegisteredAssetImporter
{
    HookId mHookId;
    std::string mExtension;
    AssetImportCallback mImportFunc;
    void* mUserData;
};

/**
 * @brief Registered pre-import callback.
 */
struct RegisteredPreImportCallback
{
    HookId mHookId;
    PreImportCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered pre-build callback.
 */
struct RegisteredPreBuildCallback
{
    HookId mHookId;
    PreBuildCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered editor mode callback.
 */
struct RegisteredEditorModeCallback
{
    HookId mHookId;
    EditorModeCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered gizmo tool.
 */
struct RegisteredGizmoTool
{
    HookId mHookId;
    std::string mToolName;
    std::string mIconText;
    std::string mTooltip;
    GizmoToolDrawCallback mDrawFunc;
    void* mUserData;
    bool mIsActive = false;
};

/**
 * @brief Registered controller server route.
 */
struct RegisteredControllerRoute
{
    HookId mHookId;
    std::string mMethod;
    std::string mPath;
    ControllerRouteCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered controller server state event.
 */
struct RegisteredControllerServerEvent
{
    HookId mHookId;
    ControllerServerEventCallback mCallback;
    void* mUserData;
};

/**
 * @brief Registered addon section of the Packaging window's "Target Options".
 */
struct RegisteredTargetOptions
{
    HookId mHookId;
    std::string mName;
    TargetOptionsDrawCallback mDrawFunc;
    void* mUserData;
};

/**
 * @brief An addon's open modal dialog (EditorUIHooks::OpenModal).
 */
struct RegisteredModal
{
    HookId mHookId;
    std::string mTitle;
    ModalDrawCallback mDrawFunc;
    void* mUserData;
    bool mOpenPending; // ImGui::OpenPopup on the next DrawModals
};

/**
 * @brief Singleton manager for editor UI hooks.
 *
 * Stores all registered hooks and provides rendering helpers.
 */
class EditorUIHookManager
{
public:
    static void Create();
    static void Destroy();
    static EditorUIHookManager* Get();

    /**
     * @brief Get the EditorUIHooks struct for plugins.
     */
    EditorUIHooks* GetHooks() { return &mHooks; }

    // ===== Menu Items =====

    /**
     * @brief Get menu items for a specific menu path.
     */
    const std::vector<RegisteredMenuItem>& GetMenuItems(const std::string& menuPath) const;

    /**
     * @brief Draw plugin menu items for a menu.
     * Call this inside ImGui::BeginMenu/EndMenu.
     */
    void DrawMenuItems(const std::string& menuPath);

    // ===== Custom Windows =====

    /**
     * @brief Get all registered windows.
     */
    const std::vector<RegisteredWindow>& GetWindows() const { return mWindows; }

    /**
     * @brief Draw all open custom windows.
     */
    void DrawWindows();

    /**
     * @brief Draw the addons' open modal dialogs (outside any window).
     */
    void DrawModals();

    /**
     * @brief Open a window by ID.
     */
    void OpenWindow(const std::string& windowId);

    /**
     * @brief Close a window by ID.
     */
    void CloseWindow(const std::string& windowId);

    /**
     * @brief Check if a window is open.
     */
    bool IsWindowOpen(const std::string& windowId) const;

    // ===== Inspectors =====

    /**
     * @brief Get inspector for a node type.
     * @return Pointer to inspector, or nullptr if none registered.
     */
    const RegisteredInspector* GetInspector(const std::string& nodeTypeName) const;

    /**
     * @brief Draw custom inspector for a node.
     * @return true if a custom inspector was drawn.
     */
    bool DrawInspector(const std::string& nodeTypeName, void* node);

    // ===== Context Menus =====

    /**
     * @brief Draw node context menu items.
     */
    void DrawNodeContextItems();

    /**
     * @brief Draw asset context menu items.
     * @param assetType The type of asset being right-clicked
     */
    void DrawAssetContextItems(const std::string& assetType);

    // ===== Top-Level Menus =====

    /**
     * @brief Draw all registered top-level menus in the viewport bar (legacy, appends at end).
     */
    void DrawTopLevelMenus();

    /**
     * @brief Draw addon top-level menus positioned after a built-in menu.
     * @param builtinPosition The position index of the built-in menu that just finished drawing.
     *        0=File, 1=Edit, 2=View, 3=World, 4=Developer, 5=Addons, 6=Extra
     */
    void DrawTopLevelMenusAtPosition(int32_t builtinPosition);

    // ===== Toolbar =====

    void DrawToolbarItems();

    // ===== Batch 2: Create/Spawn Menu Extensions =====

    void DrawNodeMenuItems(const char* category, void* parentNode);
    void DrawCustomNodeCategories(void* parentNode);

    /**
     * @brief Run every draw-callback Add Node section once inside an
     *        invisible, input-less window and record the items it draws.
     *        Items inside nested BeginMenu submenus are not expanded.
     */
    void CaptureNodeMenuDrawCallbackItems(std::vector<CapturedNodeMenuItem>& out, void* parentNode);

    /**
     * @brief Activate a captured item: re-runs its section the same way and
     *        hands ImGui a synthetic activation for the item's id, so the
     *        addon's own MenuItem branch executes.
     */
    void TriggerCapturedNodeMenuItem(const CapturedNodeMenuItem& item, void* parentNode);

    void DrawNodeMenuItemSingles(const std::string& category, void* parentNode, bool separatorBefore);

    const std::vector<RegisteredNodeMenuItem>& GetNodeMenuItemSingles() const { return mNodeMenuItemSingles; }
    void DrawCreateAssetItems();
    void DrawSpawnBasic3dItems(void* parentNode);
    void DrawSpawnBasicWidgetItems(void* parentNode);

    // ===== Scene Type Registration =====

    const std::vector<RegisteredSceneType>& GetSceneTypes() const { return mSceneTypes; }
    void FireSceneCreation(const std::string& typeName, const char* sceneName, void* rootNode);

    // ===== Batch 3: Viewport Context Menu & Overlay Drawing =====

    void DrawViewportContextItems();
    void DrawViewportOverlays(float viewportX, float viewportY, float viewportW, float viewportH);
    bool HasViewportContextItems() const;

    // ===== Batch 4: Custom Preferences =====

    const std::vector<RegisteredPreferencesPanel>& GetPreferencesPanels() const { return mPreferencesPanels; }
    void LoadAddonPreferences();
    void SaveAddonPreferences();

    // ===== Batch 5: Keyboard Shortcuts =====

    void ProcessShortcuts();

    // ===== Batch 6: Property Drawers =====

    bool DrawPropertyDrawer(const char* propertyTypeName, const char* propertyName, void* propertyOwner, int32_t propertyType);

    // ===== Batch 7: Hierarchy & Asset Browser Extensions =====

    void DrawHierarchyItemGUI(void* node, float rowX, float rowY, float rowW, float rowH);
    void DrawAssetItemGUI(const char* assetName, const char* assetType, float rowX, float rowY, float rowW, float rowH);
    void FireOnHierarchyChanged(int32_t changeType, void* node);

    // ===== Batch 8: Additional Context Menus =====

    void DrawSceneTabContextItems();
    void DrawDebugLogContextItems();
    void DrawImportMenuItems();
    void DrawAddonsMenuItems();
    void DrawPlayTargets();
    bool HasPlayTargets() const;

    // ===== Game Preview Resolution Presets =====

    const std::vector<RegisteredGamePreviewResolution>& GetGamePreviewResolutions() const { return mGamePreviewResolutions; }

    // ===== Batch 9: Drag-Drop & Asset Pipeline =====

    bool HandleDragDrop(const char* targetArea, const char* payloadType, const void* payloadData, int32_t payloadSize);
    bool HandleAssetImport(const char* filePath, const char* extension);
    bool FireOnPreAssetImport(const char* filePath);
    void FireOnPostAssetImport(const char* assetPath);

    // ===== Batch 10: Build Pipeline & Editor State =====

    bool FireOnPreBuild(int32_t platform);
    void FireOnPostBuild(int32_t platform, bool success);
    void FireOnEditorModeChanged(int32_t newMode);
    void DrawGizmoTools(void* selectedNode);
    const std::vector<RegisteredGizmoTool>& GetGizmoTools() const { return mGizmoTools; }

    // ===== Event Dispatchers =====

    void FireOnProjectOpen(const char* projectPath);
    void FireOnProjectClose(const char* projectPath);
    void FireOnProjectSave(const char* filePath);
    void FireOnSceneOpen(const char* scenePath);
    void FireOnSceneClose(const char* scenePath);
    void FireOnPackageStarted(int32_t platform);

    /** @brief Addon sections of the Packaging window's "Target Options" (any target). */
    const std::vector<RegisteredTargetOptions>& GetTargetOptions() const { return mTargetOptions; }
    void FireOnPackageFinished(int32_t platform, bool success);
    void FireOnSelectionChanged();
    void FireOnPlayModeChanged(int32_t state);
    void FireOnEditorShutdown();
    void FireOnAssetImported(const char* assetPath);
    void FireOnAssetDeleted(const char* assetPath);
    void FireOnAssetSaved(const char* assetPath);
    void FireOnAssetOpen(const char* assetName);
    void FireOnAssetOpened(const char* assetName);
    void FireOnUndoRedo();
    void FireOnAssetDropHierarchy(const char* assetName);
    void FireOnAssetDropViewport(const char* assetName);

    // ===== Controller Server Extension =====

    const std::vector<RegisteredControllerRoute>& GetControllerRoutes() const { return mControllerRoutes; }
    void FireOnControllerServerStateChanged(int32_t state);

    // ===== Batch 15: Viewport Mode dropdown =====

    /**
     * @brief Get all registered addon viewport modes.
     *
     * Order is stable: insertion order with no implicit re-sort. Callers
     * that want sortOrder-applied iteration should use GetViewportModesSorted().
     */
    const std::vector<RegisteredViewportMode>& GetViewportModes() const { return mViewportModes; }

    /**
     * @brief Return registered viewport modes sorted by sortOrder ASC,
     *        ties broken by original insertion order (stable_sort).
     */
    std::vector<const RegisteredViewportMode*> GetViewportModesSorted() const;

    /** @brief Look up a registered viewport mode by id; nullptr if missing. */
    const RegisteredViewportMode* FindViewportMode(const std::string& modeId) const;

    /**
     * @brief Fire OnActivate for the named mode (no-op if missing/null cb).
     *        Does NOT touch EditorState — caller (EditorState::SetActiveAddonViewportMode)
     *        is responsible for the id transition itself.
     */
    void FireViewportModeActivate(const std::string& modeId);

    /** @brief Fire OnDeactivate for the named mode (no-op if missing/null cb). */
    void FireViewportModeDeactivate(const std::string& modeId);

    /** @brief Fire CanActivate; true if mode allows activation (or has no gate). */
    bool CanActivateViewportMode(const std::string& modeId);

    /** @brief Tick the currently-active addon mode (no-op if none active). */
    void TickActiveViewportMode(float deltaTime);

    /** @brief Draw the currently-active addon mode's properties panel. */
    void DrawActiveViewportModePanel();

    // ===== Cleanup =====

    /**
     * @brief Remove all hooks registered by a specific hook ID.
     */
    void RemoveAllHooks(HookId hookId);

    // ===== Batch 14: OS file-drop dispatch =====

    /**
     * @brief Fan out a list of OS-dropped file paths to every registered
     *        plugin file-drop handler. Returns true if any handler claimed
     *        the drop (callback returned true) — Engine.cpp uses this to
     *        decide whether to also hand the paths to the built-in
     *        FileDropImportModal.
     */
    bool DispatchFileDrop(const std::vector<std::string>& paths);

private:
    static EditorUIHookManager* sInstance;
    EditorUIHookManager();
    ~EditorUIHookManager();

    void InitializeHooks();

    // Hook storage
    std::unordered_map<std::string, std::vector<RegisteredMenuItem>> mMenuItems;
    std::vector<RegisteredWindow> mWindows;
    std::vector<RegisteredInspector> mInspectors;
    std::vector<RegisteredContextItem> mContextItems;

    // New hook storage
    std::vector<RegisteredTopLevelMenu> mTopLevelMenus;
    std::vector<RegisteredToolbarItem> mToolbarItems;
    std::vector<RegisteredStringEventCallback> mOnProjectOpen;
    std::vector<RegisteredStringEventCallback> mOnProjectClose;
    std::vector<RegisteredStringEventCallback> mOnProjectSave;
    std::vector<RegisteredStringEventCallback> mOnSceneOpen;
    std::vector<RegisteredStringEventCallback> mOnSceneClose;
    std::vector<RegisteredPlatformEventCallback> mOnPackageStarted;
    std::vector<RegisteredPackageFinishedCallback> mOnPackageFinished;
    std::vector<RegisteredEventCallback> mOnSelectionChanged;
    std::vector<RegisteredPlayModeCallback> mOnPlayModeChanged;
    std::vector<RegisteredEventCallback> mOnEditorShutdown;
    std::vector<RegisteredStringEventCallback> mOnAssetImported;
    std::vector<RegisteredStringEventCallback> mOnAssetDeleted;
    std::vector<RegisteredStringEventCallback> mOnAssetSaved;
    std::vector<RegisteredStringEventCallback> mOnAssetOpen;
    std::vector<RegisteredStringEventCallback> mOnAssetOpened;
    std::vector<RegisteredEventCallback> mOnUndoRedo;
    std::vector<RegisteredStringEventCallback> mOnAssetDropHierarchy;
    std::vector<RegisteredStringEventCallback> mOnAssetDropViewport;

    // Batch 1: Menu items with validation
    std::vector<RegisteredMenuItemEx> mMenuItemsEx;

    // Batch 2: Create/Spawn menu extensions
    std::vector<RegisteredNodeMenuItems> mNodeMenuItems;
    std::vector<RegisteredNodeMenuItem>  mNodeMenuItemSingles;

    void RunNodeMenuDrawCallbacksHidden(void* parentNode, int32_t onlyCallbackIndex,
                                        unsigned int activateId,
                                        std::vector<CapturedNodeMenuItem>* capture);
    std::vector<RegisteredCreateAssetItems> mCreateAssetItems;
    std::vector<RegisteredCreateAssetItem>  mCreateAssetItemSingles;
    std::vector<RegisteredSpawnItems> mSpawnBasic3dItems;
    std::vector<RegisteredSpawnItems> mSpawnBasicWidgetItems;

    // Scene type registration
    std::vector<RegisteredSceneType> mSceneTypes;

    // Batch 3: Viewport context + overlays
    std::vector<RegisteredViewportContextItem> mViewportContextItems;
    std::vector<RegisteredViewportOverlay> mViewportOverlays;

    // Batch 4: Preferences panels
    std::vector<RegisteredPreferencesPanel> mPreferencesPanels;

    // Batch 5: Keyboard shortcuts
    std::vector<RegisteredShortcut> mShortcuts;

    // Batch 6: Property drawers
    std::vector<RegisteredPropertyDrawer> mPropertyDrawers;

    // Batch 7: Hierarchy & asset browser
    std::vector<RegisteredHierarchyItemGUI> mHierarchyItemGUI;
    std::vector<RegisteredAssetItemGUI> mAssetItemGUI;
    std::vector<RegisteredHierarchyChangedCallback> mOnHierarchyChanged;

    // Game Preview resolution presets
    std::vector<RegisteredGamePreviewResolution> mGamePreviewResolutions;

    // Batch 8: Additional context menus
    std::vector<RegisteredSimpleContextItem> mSceneTabContextItems;
    std::vector<RegisteredSimpleContextItem> mDebugLogContextItems;
    std::vector<RegisteredSimpleContextItem> mImportMenuItems;
    std::vector<RegisteredSimpleContextItem> mAddonsMenuItems;
    std::vector<RegisteredPlayTarget> mPlayTargets;

    // Batch 14: OS file-drop dispatch
    std::vector<RegisteredFileDropHandler> mFileDropHandlers;

    // Batch 15: Addon-contributed viewport modes (dropdown entries).
    // Insertion order is preserved; GetViewportModesSorted() applies sortOrder
    // at read time. The active mode id lives on EditorState, not here.
    std::vector<RegisteredViewportMode> mViewportModes;

    // Batch 9: Drag-drop & asset pipeline
    std::vector<RegisteredDragDropHandler> mDragDropHandlers;
    std::vector<RegisteredAssetImporter> mAssetImporters;
    std::vector<RegisteredPreImportCallback> mOnPreAssetImport;
    std::vector<RegisteredStringEventCallback> mOnPostAssetImport;

    // Batch 10: Build pipeline & editor state
    std::vector<RegisteredPreBuildCallback> mOnPreBuild;
    std::vector<RegisteredPackageFinishedCallback> mOnPostBuild;
    std::vector<RegisteredEditorModeCallback> mOnEditorModeChanged;
    std::vector<RegisteredGizmoTool> mGizmoTools;

    // Controller Server hooks
    std::vector<RegisteredControllerRoute> mControllerRoutes;
    std::vector<RegisteredControllerServerEvent> mOnControllerServerStateChanged;

    // Batch 11: Build target registry (addon-provided + engine built-ins)
    BuildTargetRegistry mBuildTargets;

    // Addon sections of "Target Options", drawn for every target
    std::vector<RegisteredTargetOptions> mTargetOptions;

    // Addon modal dialogs that are open
    std::vector<RegisteredModal> mModals;

public:
    /** @brief Access the build-target registry (built-in + addon-provided). */
    BuildTargetRegistry& GetBuildTargets() { return mBuildTargets; }
    const BuildTargetRegistry& GetBuildTargets() const { return mBuildTargets; }

private:
    // Empty vector for returning when menu not found
    std::vector<RegisteredMenuItem> mEmptyMenuItems;

    // Hooks struct passed to plugins. Value-initialized: it's an aggregate of
    // raw function pointers with no default member initializers, so anything
    // InitializeHooks misses would otherwise be indeterminate rather than
    // null — and every doc comment in EditorUIHooks.h tells plugins to
    // null-check before calling.
    EditorUIHooks mHooks{};

    // Helper: Parse key binding string to shortcut fields
    void ParseKeyBinding(RegisteredShortcut& shortcut);
};

/**
 * @brief Generate a HookId from a string identifier.
 */
HookId GenerateHookId(const char* identifier);

#endif // EDITOR
