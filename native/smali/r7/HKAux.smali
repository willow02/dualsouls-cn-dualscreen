.class public Lcom/radit/hkaux/HKAux;
.super Ljava/lang/Object;
.source "HKAux.java"


# static fields
.field static activity:Landroid/app/Activity;

.field static volatile cleanTapSeq:I

.field static volatile cleanTapX:F

.field static volatile cleanTapY:F

.field static downTimeMs:J

.field static downX:F

.field static downY:F

.field static gestureMaxPointers:I

.field static gpu:Z

.field static pres:Landroid/app/Presentation;

.field static surfaceView:Landroid/view/SurfaceView;

.field static volatile t0x:F

.field static volatile t0y:F

.field static volatile t1x:F

.field static volatile t1y:F

.field static volatile tapSeq:I

.field static volatile touchCount:I

.field static volatile touchX:F

.field static volatile touchY:F


# direct methods
.method static constructor <clinit>()V
    .locals 2

    .line 22
    :try_start_0
    const-string v0, "hkgpu"

    invoke-static {v0}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V
    :try_end_0
    .catchall {:try_start_0 .. :try_end_0} :catchall_0

    :catchall_0
    const/4 v0, 0x1

    .line 29
    sput-boolean v0, Lcom/radit/hkaux/HKAux;->gpu:Z

    const/high16 v0, -0x40800000    # -1.0f

    .line 36
    sput v0, Lcom/radit/hkaux/HKAux;->touchX:F

    sput v0, Lcom/radit/hkaux/HKAux;->touchY:F

    const/4 v1, 0x0

    .line 37
    sput v1, Lcom/radit/hkaux/HKAux;->tapSeq:I

    .line 40
    sput v1, Lcom/radit/hkaux/HKAux;->touchCount:I

    .line 41
    sput v0, Lcom/radit/hkaux/HKAux;->t0x:F

    sput v0, Lcom/radit/hkaux/HKAux;->t0y:F

    sput v0, Lcom/radit/hkaux/HKAux;->t1x:F

    sput v0, Lcom/radit/hkaux/HKAux;->t1y:F

    .line 42
    sput v1, Lcom/radit/hkaux/HKAux;->cleanTapSeq:I

    .line 43
    sput v0, Lcom/radit/hkaux/HKAux;->cleanTapX:F

    sput v0, Lcom/radit/hkaux/HKAux;->cleanTapY:F

    return-void
.end method

.method public constructor <init>()V
    .locals 0

    .line 21
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V

    return-void
.end method

.method public static getCleanTapSeq()I
    .locals 1

    .line 53
    sget v0, Lcom/radit/hkaux/HKAux;->cleanTapSeq:I

    return v0
.end method

.method public static getCleanTapX()F
    .locals 2

    .line 54
    sget v0, Lcom/radit/hkaux/HKAux;->cleanTapX:F

    sget v1, Lcom/radit/hkaux/HKAux;->cleanTapY:F

    invoke-static {v0, v1}, Lcom/radit/hkaux/HKAux;->nativeRemapMenuTapX(FF)F

    move-result v0

    return v0
.end method

.method public static getCleanTapY()F
    .locals 2

    .line 55
    sget v0, Lcom/radit/hkaux/HKAux;->cleanTapY:F

    sget v1, Lcom/radit/hkaux/HKAux;->cleanTapX:F

    invoke-static {v1, v0}, Lcom/radit/hkaux/HKAux;->nativeRemapMenuTapY(FF)F

    move-result v0

    return v0
.end method

.method public static getT0X()F
    .locals 1

    .line 49
    sget v0, Lcom/radit/hkaux/HKAux;->t0x:F

    invoke-static {v0}, Lcom/radit/hkaux/HKAux;->nativeRemapTouchX(F)F

    move-result v0

    return v0
.end method

.method public static getT0Y()F
    .locals 1

    .line 50
    sget v0, Lcom/radit/hkaux/HKAux;->t0y:F

    invoke-static {v0}, Lcom/radit/hkaux/HKAux;->nativeRemapTouchY(F)F

    move-result v0

    return v0
.end method

.method public static getT1X()F
    .locals 1

    .line 51
    sget v0, Lcom/radit/hkaux/HKAux;->t1x:F

    invoke-static {v0}, Lcom/radit/hkaux/HKAux;->nativeRemapTouchX(F)F

    move-result v0

    return v0
.end method

.method public static getT1Y()F
    .locals 1

    .line 52
    sget v0, Lcom/radit/hkaux/HKAux;->t1y:F

    invoke-static {v0}, Lcom/radit/hkaux/HKAux;->nativeRemapTouchY(F)F

    move-result v0

    return v0
.end method

.method public static getTapSeq()I
    .locals 1

    .line 47
    sget v0, Lcom/radit/hkaux/HKAux;->tapSeq:I

    return v0
.end method

.method public static getTouchCount()I
    .locals 1

    .line 48
    sget v0, Lcom/radit/hkaux/HKAux;->touchCount:I

    return v0
.end method

.method public static getTouchX()F
    .locals 2

    .line 45
    sget v0, Lcom/radit/hkaux/HKAux;->touchX:F

    sget v1, Lcom/radit/hkaux/HKAux;->touchY:F

    invoke-static {v0, v1}, Lcom/radit/hkaux/HKAux;->nativeRemapTabTouchX(FF)F

    move-result v0

    return v0
.end method

.method public static getTouchY()F
    .locals 2

    .line 46
    sget v0, Lcom/radit/hkaux/HKAux;->touchY:F

    sget v1, Lcom/radit/hkaux/HKAux;->touchX:F

    invoke-static {v1, v0}, Lcom/radit/hkaux/HKAux;->nativeRemapTabTouchY(FF)F

    move-result v0

    return v0
.end method

.method public static hasSecondary(Landroid/app/Activity;)Z
    .locals 5

    const/4 v0, 0x0

    .line 95
    :try_start_0
    const-string v1, "display"

    invoke-virtual {p0, v1}, Landroid/app/Activity;->getSystemService(Ljava/lang/String;)Ljava/lang/Object;

    move-result-object p0

    check-cast p0, Landroid/hardware/display/DisplayManager;

    .line 96
    const-string v1, "android.hardware.display.category.PRESENTATION"

    invoke-virtual {p0, v1}, Landroid/hardware/display/DisplayManager;->getDisplays(Ljava/lang/String;)[Landroid/view/Display;

    move-result-object v1

    const/4 v2, 0x1

    if-eqz v1, :cond_0

    .line 97
    array-length v1, v1

    if-lez v1, :cond_0

    return v2

    .line 98
    :cond_0
    invoke-virtual {p0}, Landroid/hardware/display/DisplayManager;->getDisplays()[Landroid/view/Display;

    move-result-object p0

    if-eqz p0, :cond_2

    .line 100
    array-length v1, p0

    move v3, v0

    :goto_0
    if-ge v3, v1, :cond_2

    aget-object v4, p0, v3

    .line 101
    invoke-virtual {v4}, Landroid/view/Display;->getDisplayId()I

    move-result v4
    :try_end_0
    .catchall {:try_start_0 .. :try_end_0} :catchall_0

    if-eqz v4, :cond_1

    return v2

    :cond_1
    add-int/lit8 v3, v3, 0x1

    goto :goto_0

    :catchall_0
    move-exception p0

    .line 105
    new-instance v1, Ljava/lang/StringBuilder;

    const-string v2, "hasSecondary failed: "

    invoke-direct {v1, v2}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V

    invoke-virtual {v1, p0}, Ljava/lang/StringBuilder;->append(Ljava/lang/Object;)Ljava/lang/StringBuilder;

    move-result-object p0

    invoke-virtual {p0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;

    move-result-object p0

    const-string v1, "HKAux"

    invoke-static {v1, p0}, Landroid/util/Log;->i(Ljava/lang/String;Ljava/lang/String;)I

    :cond_2
    return v0
.end method

.method static hideBars(Landroid/view/Window;)V
    .locals 3

    if-nez p0, :cond_0

    goto :goto_0

    .line 65
    :cond_0
    :try_start_0
    invoke-virtual {p0}, Landroid/view/Window;->getDecorView()Landroid/view/View;

    move-result-object v0

    .line 66
    sget v1, Landroid/os/Build$VERSION;->SDK_INT:I
    :try_end_0
    .catchall {:try_start_0 .. :try_end_0} :catchall_1

    const/16 v2, 0x1e

    if-lt v1, v2, :cond_1

    const/4 v1, 0x0

    .line 68
    :try_start_1
    invoke-virtual {p0, v1}, Landroid/view/Window;->setDecorFitsSystemWindows(Z)V

    .line 69
    invoke-virtual {p0}, Landroid/view/Window;->getInsetsController()Landroid/view/WindowInsetsController;

    move-result-object p0

    if-eqz p0, :cond_1

    .line 71
    invoke-static {}, Landroid/view/WindowInsets$Type;->statusBars()I

    move-result v1

    invoke-static {}, Landroid/view/WindowInsets$Type;->navigationBars()I

    move-result v2

    or-int/2addr v1, v2

    invoke-interface {p0, v1}, Landroid/view/WindowInsetsController;->hide(I)V

    const/4 v1, 0x2

    .line 72
    invoke-interface {p0, v1}, Landroid/view/WindowInsetsController;->setSystemBarsBehavior(I)V
    :try_end_1
    .catchall {:try_start_1 .. :try_end_1} :catchall_0

    :catchall_0
    :cond_1
    const/16 p0, 0x1706

    .line 79
    :try_start_2
    invoke-virtual {v0, p0}, Landroid/view/View;->setSystemUiVisibility(I)V

    .line 80
    new-instance p0, Lcom/radit/hkaux/HKAux$1;

    invoke-direct {p0, v0}, Lcom/radit/hkaux/HKAux$1;-><init>(Landroid/view/View;)V

    invoke-virtual {v0, p0}, Landroid/view/View;->setOnSystemUiVisibilityChangeListener(Landroid/view/View$OnSystemUiVisibilityChangeListener;)V
    :try_end_2
    .catchall {:try_start_2 .. :try_end_2} :catchall_1

    :catchall_1
    :goto_0
    return-void
.end method

.method static native nativeClearSurface()V
.end method

.method public static native nativeRemapTouchX(F)F
.end method

.method public static native nativeRemapTouchY(F)F
.end method

.method public static native nativeRemapTabTouchX(FF)F
.end method

.method public static native nativeRemapTabTouchY(FF)F
.end method

.method public static native nativeRemapMenuTapX(FF)F
.end method

.method public static native nativeRemapMenuTapY(FF)F
.end method

.method static native nativeSetSurface(Landroid/view/Surface;)V
.end method

.method public static setShown(Z)V
    .locals 3

    .line 207
    sget-object v0, Lcom/radit/hkaux/HKAux;->activity:Landroid/app/Activity;

    .line 208
    sget-object v1, Lcom/radit/hkaux/HKAux;->pres:Landroid/app/Presentation;

    if-eqz v0, :cond_1

    if-nez v1, :cond_0

    goto :goto_0

    .line 210
    :cond_0
    new-instance v2, Lcom/radit/hkaux/HKAux$3;

    invoke-direct {v2, p0, v1, v0}, Lcom/radit/hkaux/HKAux$3;-><init>(ZLandroid/app/Presentation;Landroid/app/Activity;)V

    invoke-virtual {v0, v2}, Landroid/app/Activity;->runOnUiThread(Ljava/lang/Runnable;)V

    :cond_1
    :goto_0
    return-void
.end method

.method public static start(Landroid/app/Activity;Z)Z
    .locals 8

    const/4 v0, 0x0

    .line 112
    :try_start_0
    const-string v1, "display"

    invoke-virtual {p0, v1}, Landroid/app/Activity;->getSystemService(Ljava/lang/String;)Ljava/lang/Object;

    move-result-object v1

    check-cast v1, Landroid/hardware/display/DisplayManager;

    .line 113
    const-string v2, "android.hardware.display.category.PRESENTATION"

    invoke-virtual {v1, v2}, Landroid/hardware/display/DisplayManager;->getDisplays(Ljava/lang/String;)[Landroid/view/Display;

    move-result-object v2

    if-eqz v2, :cond_0

    .line 114
    array-length v3, v2

    if-lez v3, :cond_0

    aget-object v3, v2, v0

    goto :goto_0

    :cond_0
    const/4 v3, 0x0

    :goto_0
    if-nez v3, :cond_2

    .line 119
    invoke-virtual {v1}, Landroid/hardware/display/DisplayManager;->getDisplays()[Landroid/view/Display;

    move-result-object v1

    if-eqz v1, :cond_2

    .line 121
    array-length v4, v1

    move v5, v0

    :goto_1
    if-ge v5, v4, :cond_2

    aget-object v6, v1, v5

    .line 122
    invoke-virtual {v6}, Landroid/view/Display;->getDisplayId()I

    move-result v7

    if-eqz v7, :cond_1

    move-object v3, v6

    goto :goto_2

    :cond_1
    add-int/lit8 v5, v5, 0x1

    goto :goto_1

    .line 126
    :cond_2
    :goto_2
    const-string v1, "HKAux"

    new-instance v4, Ljava/lang/StringBuilder;

    invoke-direct {v4}, Ljava/lang/StringBuilder;-><init>()V

    const-string v5, "start: presDisplays="

    invoke-virtual {v4, v5}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;

    move-result-object v4

    if-nez v2, :cond_3

    move v2, v0

    goto :goto_3

    :cond_3
    array-length v2, v2

    :goto_3
    invoke-virtual {v4, v2}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;

    move-result-object v2

    const-string v4, " target="

    invoke-virtual {v2, v4}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;

    move-result-object v2

    if-nez v3, :cond_4

    .line 127
    const-string v4, "null"

    goto :goto_4

    :cond_4
    invoke-virtual {v3}, Landroid/view/Display;->getDisplayId()I

    move-result v4

    invoke-static {v4}, Ljava/lang/String;->valueOf(I)Ljava/lang/String;

    move-result-object v4

    :goto_4
    invoke-virtual {v2, v4}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;

    move-result-object v2

    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;

    move-result-object v2

    .line 126
    invoke-static {v1, v2}, Landroid/util/Log;->i(Ljava/lang/String;Ljava/lang/String;)I

    if-nez v3, :cond_5

    return v0

    .line 130
    :cond_5
    sput-boolean p1, Lcom/radit/hkaux/HKAux;->gpu:Z

    .line 131
    sput-object p0, Lcom/radit/hkaux/HKAux;->activity:Landroid/app/Activity;

    .line 132
    new-instance p1, Lcom/radit/hkaux/HKAux$2;

    invoke-direct {p1, p0, v3}, Lcom/radit/hkaux/HKAux$2;-><init>(Landroid/app/Activity;Landroid/view/Display;)V

    invoke-virtual {p0, p1}, Landroid/app/Activity;->runOnUiThread(Ljava/lang/Runnable;)V
    :try_end_0
    .catchall {:try_start_0 .. :try_end_0} :catchall_0

    const/4 p0, 0x1

    return p0

    :catchall_0
    return v0
.end method
