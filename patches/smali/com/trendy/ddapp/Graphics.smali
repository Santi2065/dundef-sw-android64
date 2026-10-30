.class final Lcom/trendy/ddapp/Graphics;
.super Ljava/lang/Object;
.source "Graphics.java"


# static fields
.field private static final SCALES:[I

.field private static display:Landroid/view/Display;

.field private static volatile fps:I

.field private static next:J


# direct methods
.method static constructor <clinit>()V
    .locals 3

    .line 31
    const/16 v0, 0x4b

    const/16 v1, 0x32

    const/16 v2, 0x64

    filled-new-array {v2, v0, v1}, [I

    move-result-object v0

    sput-object v0, Lcom/trendy/ddapp/Graphics;->SCALES:[I

    .line 33
    const/4 v0, -0x1

    sput v0, Lcom/trendy/ddapp/Graphics;->fps:I

    return-void
.end method

.method constructor <init>()V
    .locals 0

    .line 30
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V

    return-void
.end method

.method static synthetic access$000(Landroid/app/Activity;)V
    .locals 0

    .line 30
    invoke-static {p0}, Lcom/trendy/ddapp/Graphics;->show(Landroid/app/Activity;)V

    return-void
.end method

.method static synthetic access$102(I)I
    .locals 0

    .line 30
    sput p0, Lcom/trendy/ddapp/Graphics;->fps:I

    return p0
.end method

.method static addButton(Landroid/app/AlertDialog$Builder;Landroid/app/Activity;)V
    .locals 1

    .line 71
    new-instance v0, Lcom/trendy/ddapp/Graphics$1;

    invoke-direct {v0, p1}, Lcom/trendy/ddapp/Graphics$1;-><init>(Landroid/app/Activity;)V

    const-string p1, "Graphics"

    invoke-virtual {p0, p1, v0}, Landroid/app/AlertDialog$Builder;->setNeutralButton(Ljava/lang/CharSequence;Landroid/content/DialogInterface$OnClickListener;)Landroid/app/AlertDialog$Builder;

    .line 77
    return-void
.end method

.method static beforeSwap(Landroid/app/Activity;)V
    .locals 7

    .line 55
    invoke-static {p0}, Lcom/trendy/ddapp/Graphics;->cap(Landroid/app/Activity;)I

    move-result v0

    .line 56
    sget-object v1, Lcom/trendy/ddapp/Graphics;->display:Landroid/view/Display;

    if-nez v1, :cond_0

    invoke-virtual {p0}, Landroid/app/Activity;->getWindowManager()Landroid/view/WindowManager;

    move-result-object p0

    invoke-interface {p0}, Landroid/view/WindowManager;->getDefaultDisplay()Landroid/view/Display;

    move-result-object p0

    sput-object p0, Lcom/trendy/ddapp/Graphics;->display:Landroid/view/Display;

    .line 57
    :cond_0
    if-eqz v0, :cond_4

    int-to-float p0, v0

    sget-object v1, Lcom/trendy/ddapp/Graphics;->display:Landroid/view/Display;

    invoke-virtual {v1}, Landroid/view/Display;->getRefreshRate()F

    move-result v1

    const/high16 v2, 0x3f800000    # 1.0f

    sub-float/2addr v1, v2

    cmpl-float p0, p0, v1

    if-ltz p0, :cond_1

    goto :goto_1

    .line 60
    :cond_1
    invoke-static {}, Ljava/lang/System;->nanoTime()J

    move-result-wide v1

    .line 61
    sget-wide v3, Lcom/trendy/ddapp/Graphics;->next:J

    cmp-long p0, v1, v3

    const-wide/32 v3, 0x3b9aca00

    if-ltz p0, :cond_2

    .line 62
    int-to-long v5, v0

    div-long/2addr v3, v5

    add-long/2addr v1, v3

    sput-wide v1, Lcom/trendy/ddapp/Graphics;->next:J

    .line 63
    return-void

    .line 65
    :cond_2
    :goto_0
    sget-wide v1, Lcom/trendy/ddapp/Graphics;->next:J

    invoke-static {}, Ljava/lang/System;->nanoTime()J

    move-result-wide v5

    sub-long/2addr v1, v5

    const-wide/16 v5, 0x0

    cmp-long p0, v1, v5

    if-lez p0, :cond_3

    invoke-static {v1, v2}, Ljava/util/concurrent/locks/LockSupport;->parkNanos(J)V

    goto :goto_0

    .line 66
    :cond_3
    sget-wide v1, Lcom/trendy/ddapp/Graphics;->next:J

    int-to-long v5, v0

    div-long/2addr v3, v5

    add-long/2addr v1, v3

    sput-wide v1, Lcom/trendy/ddapp/Graphics;->next:J

    .line 67
    return-void

    .line 57
    :cond_4
    :goto_1
    return-void
.end method

.method private static cap(Landroid/app/Activity;)I
    .locals 2

    .line 80
    sget v0, Lcom/trendy/ddapp/Graphics;->fps:I

    if-gez v0, :cond_0

    invoke-static {p0}, Lcom/trendy/ddapp/Graphics;->prefs(Landroid/app/Activity;)Landroid/content/SharedPreferences;

    move-result-object p0

    const-string v0, "fps"

    const/4 v1, 0x0

    invoke-interface {p0, v0, v1}, Landroid/content/SharedPreferences;->getInt(Ljava/lang/String;I)I

    move-result p0

    sput p0, Lcom/trendy/ddapp/Graphics;->fps:I

    .line 81
    :cond_0
    sget p0, Lcom/trendy/ddapp/Graphics;->fps:I

    return p0
.end method

.method private static label(Landroid/app/Activity;Ljava/lang/String;I)Landroid/widget/TextView;
    .locals 1

    .line 147
    new-instance v0, Landroid/widget/TextView;

    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V

    .line 148
    invoke-virtual {v0, p1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V

    .line 149
    div-int/lit8 p2, p2, 0x2

    const/4 p0, 0x0

    invoke-virtual {v0, p0, p2, p0, p0}, Landroid/widget/TextView;->setPadding(IIII)V

    .line 150
    return-object v0
.end method

.method private static option(Landroid/app/Activity;ILjava/lang/String;Z)Landroid/widget/RadioButton;
    .locals 1

    .line 154
    new-instance v0, Landroid/widget/RadioButton;

    invoke-direct {v0, p0}, Landroid/widget/RadioButton;-><init>(Landroid/content/Context;)V

    .line 155
    invoke-virtual {v0, p1}, Landroid/widget/RadioButton;->setId(I)V

    .line 156
    invoke-virtual {v0, p2}, Landroid/widget/RadioButton;->setText(Ljava/lang/CharSequence;)V

    .line 157
    invoke-virtual {v0, p3}, Landroid/widget/RadioButton;->setChecked(Z)V

    .line 158
    return-object v0
.end method

.method private static prefs(Landroid/app/Activity;)Landroid/content/SharedPreferences;
    .locals 2

    .line 38
    const-string v0, "ddport"

    const/4 v1, 0x0

    invoke-virtual {p0, v0, v1}, Landroid/app/Activity;->getSharedPreferences(Ljava/lang/String;I)Landroid/content/SharedPreferences;

    move-result-object p0

    return-object p0
.end method

.method private static rates(Landroid/app/Activity;)[Ljava/lang/Integer;
    .locals 8

    .line 86
    invoke-virtual {p0}, Landroid/app/Activity;->getWindowManager()Landroid/view/WindowManager;

    move-result-object p0

    invoke-interface {p0}, Landroid/view/WindowManager;->getDefaultDisplay()Landroid/view/Display;

    move-result-object p0

    .line 87
    invoke-virtual {p0}, Landroid/view/Display;->getMode()Landroid/view/Display$Mode;

    move-result-object v0

    .line 88
    new-instance v1, Ljava/util/TreeSet;

    invoke-direct {v1}, Ljava/util/TreeSet;-><init>()V

    .line 89
    const/16 v2, 0x1e

    invoke-static {v2}, Ljava/lang/Integer;->valueOf(I)Ljava/lang/Integer;

    move-result-object v2

    invoke-virtual {v1, v2}, Ljava/util/TreeSet;->add(Ljava/lang/Object;)Z

    .line 90
    const/16 v2, 0x3c

    invoke-static {v2}, Ljava/lang/Integer;->valueOf(I)Ljava/lang/Integer;

    move-result-object v2

    invoke-virtual {v1, v2}, Ljava/util/TreeSet;->add(Ljava/lang/Object;)Z

    .line 91
    invoke-virtual {p0}, Landroid/view/Display;->getSupportedModes()[Landroid/view/Display$Mode;

    move-result-object p0

    array-length v2, p0

    const/4 v3, 0x0

    move v4, v3

    :goto_0
    if-ge v4, v2, :cond_1

    aget-object v5, p0, v4

    .line 92
    invoke-virtual {v5}, Landroid/view/Display$Mode;->getPhysicalWidth()I

    move-result v6

    invoke-virtual {v0}, Landroid/view/Display$Mode;->getPhysicalWidth()I

    move-result v7

    if-ne v6, v7, :cond_0

    invoke-virtual {v5}, Landroid/view/Display$Mode;->getPhysicalHeight()I

    move-result v6

    invoke-virtual {v0}, Landroid/view/Display$Mode;->getPhysicalHeight()I

    move-result v7

    if-ne v6, v7, :cond_0

    .line 93
    invoke-virtual {v5}, Landroid/view/Display$Mode;->getRefreshRate()F

    move-result v5

    invoke-static {v5}, Ljava/lang/Math;->round(F)I

    move-result v5

    invoke-static {v5}, Ljava/lang/Integer;->valueOf(I)Ljava/lang/Integer;

    move-result-object v5

    invoke-virtual {v1, v5}, Ljava/util/TreeSet;->add(Ljava/lang/Object;)Z

    .line 91
    :cond_0
    add-int/lit8 v4, v4, 0x1

    goto :goto_0

    .line 96
    :cond_1
    new-array p0, v3, [Ljava/lang/Integer;

    invoke-virtual {v1, p0}, Ljava/util/TreeSet;->toArray([Ljava/lang/Object;)[Ljava/lang/Object;

    move-result-object p0

    check-cast p0, [Ljava/lang/Integer;

    return-object p0
.end method

.method static refreshRate(Landroid/app/Activity;)F
    .locals 1

    .line 48
    invoke-static {p0}, Lcom/trendy/ddapp/Graphics;->cap(Landroid/app/Activity;)I

    move-result v0

    .line 49
    invoke-static {p0}, Lcom/trendy/ddapp/Graphics;->rates(Landroid/app/Activity;)[Ljava/lang/Integer;

    move-result-object p0

    .line 50
    if-nez v0, :cond_0

    array-length v0, p0

    add-int/lit8 v0, v0, -0x1

    aget-object p0, p0, v0

    invoke-virtual {p0}, Ljava/lang/Integer;->intValue()I

    move-result p0

    goto :goto_0

    :cond_0
    const/16 p0, 0x3c

    invoke-static {v0, p0}, Ljava/lang/Math;->max(II)I

    move-result p0

    :goto_0
    int-to-float p0, p0

    return p0
.end method

.method static scale(Landroid/app/Activity;)F
    .locals 2

    .line 43
    invoke-static {p0}, Lcom/trendy/ddapp/Graphics;->prefs(Landroid/app/Activity;)Landroid/content/SharedPreferences;

    move-result-object p0

    const-string v0, "scale"

    const/16 v1, 0x64

    invoke-interface {p0, v0, v1}, Landroid/content/SharedPreferences;->getInt(Ljava/lang/String;I)I

    move-result p0

    int-to-float p0, p0

    const/high16 v0, 0x42c80000    # 100.0f

    div-float/2addr p0, v0

    return p0
.end method

.method private static show(Landroid/app/Activity;)V
    .locals 16

    .line 100
    move-object/from16 v0, p0

    invoke-static/range {p0 .. p0}, Lcom/trendy/ddapp/Graphics;->prefs(Landroid/app/Activity;)Landroid/content/SharedPreferences;

    move-result-object v1

    .line 101
    const v2, 0x1020002

    invoke-virtual {v0, v2}, Landroid/app/Activity;->findViewById(I)Landroid/view/View;

    move-result-object v2

    .line 102
    invoke-virtual {v2}, Landroid/view/View;->getWidth()I

    move-result v3

    invoke-virtual {v2}, Landroid/view/View;->getHeight()I

    move-result v2

    .line 103
    invoke-virtual/range {p0 .. p0}, Landroid/app/Activity;->getResources()Landroid/content/res/Resources;

    move-result-object v4

    invoke-virtual {v4}, Landroid/content/res/Resources;->getDisplayMetrics()Landroid/util/DisplayMetrics;

    move-result-object v4

    iget v4, v4, Landroid/util/DisplayMetrics;->density:F

    const/high16 v5, 0x41a00000    # 20.0f

    mul-float/2addr v4, v5

    invoke-static {v4}, Ljava/lang/Math;->round(F)I

    move-result v4

    .line 105
    new-instance v5, Landroid/widget/LinearLayout;

    invoke-direct {v5, v0}, Landroid/widget/LinearLayout;-><init>(Landroid/content/Context;)V

    .line 106
    const/4 v6, 0x1

    invoke-virtual {v5, v6}, Landroid/widget/LinearLayout;->setOrientation(I)V

    .line 107
    div-int/lit8 v7, v4, 0x2

    const/4 v8, 0x0

    invoke-virtual {v5, v4, v7, v4, v8}, Landroid/widget/LinearLayout;->setPadding(IIII)V

    .line 109
    const-string v7, "Resolution (applies the next time the game starts)"

    invoke-static {v0, v7, v4}, Lcom/trendy/ddapp/Graphics;->label(Landroid/app/Activity;Ljava/lang/String;I)Landroid/widget/TextView;

    move-result-object v7

    invoke-virtual {v5, v7}, Landroid/widget/LinearLayout;->addView(Landroid/view/View;)V

    .line 110
    new-instance v7, Landroid/widget/RadioGroup;

    invoke-direct {v7, v0}, Landroid/widget/RadioGroup;-><init>(Landroid/content/Context;)V

    .line 111
    const-string v9, "scale"

    const/16 v10, 0x64

    invoke-interface {v1, v9, v10}, Landroid/content/SharedPreferences;->getInt(Ljava/lang/String;I)I

    move-result v9

    .line 112
    sget-object v11, Lcom/trendy/ddapp/Graphics;->SCALES:[I

    array-length v12, v11

    move v13, v8

    :goto_0
    if-ge v13, v12, :cond_1

    aget v14, v11, v13

    .line 113
    new-instance v15, Ljava/lang/StringBuilder;

    invoke-direct {v15}, Ljava/lang/StringBuilder;-><init>()V

    invoke-virtual {v15, v14}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;

    move-result-object v15

    const-string v8, "%  ("

    invoke-virtual {v15, v8}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;

    move-result-object v8

    mul-int v15, v3, v14

    div-int/2addr v15, v10

    invoke-virtual {v8, v15}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;

    move-result-object v8

    const-string v15, " \u00d7 "

    invoke-virtual {v8, v15}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;

    move-result-object v8

    mul-int v15, v2, v14

    div-int/2addr v15, v10

    invoke-virtual {v8, v15}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;

    move-result-object v8

    const-string v15, ")"

    invoke-virtual {v8, v15}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;

    move-result-object v8

    invoke-virtual {v8}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;

    move-result-object v8

    if-ne v14, v9, :cond_0

    move v15, v6

    goto :goto_1

    :cond_0
    const/4 v15, 0x0

    :goto_1
    invoke-static {v0, v14, v8, v15}, Lcom/trendy/ddapp/Graphics;->option(Landroid/app/Activity;ILjava/lang/String;Z)Landroid/widget/RadioButton;

    move-result-object v8

    invoke-virtual {v7, v8}, Landroid/widget/RadioGroup;->addView(Landroid/view/View;)V

    .line 112
    add-int/lit8 v13, v13, 0x1

    const/4 v8, 0x0

    goto :goto_0

    .line 115
    :cond_1
    invoke-virtual {v5, v7}, Landroid/widget/LinearLayout;->addView(Landroid/view/View;)V

    .line 117
    const-string v2, "Frame rate"

    invoke-static {v0, v2, v4}, Lcom/trendy/ddapp/Graphics;->label(Landroid/app/Activity;Ljava/lang/String;I)Landroid/widget/TextView;

    move-result-object v2

    invoke-virtual {v5, v2}, Landroid/widget/LinearLayout;->addView(Landroid/view/View;)V

    .line 118
    new-instance v2, Landroid/widget/RadioGroup;

    invoke-direct {v2, v0}, Landroid/widget/RadioGroup;-><init>(Landroid/content/Context;)V

    .line 119
    invoke-static/range {p0 .. p0}, Lcom/trendy/ddapp/Graphics;->rates(Landroid/app/Activity;)[Ljava/lang/Integer;

    move-result-object v3

    .line 120
    invoke-static/range {p0 .. p0}, Lcom/trendy/ddapp/Graphics;->cap(Landroid/app/Activity;)I

    move-result v4

    if-nez v4, :cond_2

    array-length v4, v3

    sub-int/2addr v4, v6

    aget-object v4, v3, v4

    invoke-virtual {v4}, Ljava/lang/Integer;->intValue()I

    move-result v4

    goto :goto_2

    :cond_2
    invoke-static/range {p0 .. p0}, Lcom/trendy/ddapp/Graphics;->cap(Landroid/app/Activity;)I

    move-result v4

    .line 121
    :goto_2
    const/4 v8, 0x0

    :goto_3
    array-length v9, v3

    if-ge v8, v9, :cond_5

    .line 122
    new-instance v9, Ljava/lang/StringBuilder;

    invoke-direct {v9}, Ljava/lang/StringBuilder;-><init>()V

    aget-object v10, v3, v8

    invoke-virtual {v9, v10}, Ljava/lang/StringBuilder;->append(Ljava/lang/Object;)Ljava/lang/StringBuilder;

    move-result-object v9

    const-string v10, " fps"

    invoke-virtual {v9, v10}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;

    move-result-object v9

    array-length v10, v3

    sub-int/2addr v10, v6

    if-ne v8, v10, :cond_3

    const-string v10, "  (default)"

    goto :goto_4

    :cond_3
    const-string v10, ""

    :goto_4
    invoke-virtual {v9, v10}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;

    move-result-object v9

    invoke-virtual {v9}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;

    move-result-object v9

    .line 123
    aget-object v10, v3, v8

    invoke-virtual {v10}, Ljava/lang/Integer;->intValue()I

    move-result v10

    aget-object v11, v3, v8

    invoke-virtual {v11}, Ljava/lang/Integer;->intValue()I

    move-result v11

    if-ne v11, v4, :cond_4

    move v11, v6

    goto :goto_5

    :cond_4
    const/4 v11, 0x0

    :goto_5
    invoke-static {v0, v10, v9, v11}, Lcom/trendy/ddapp/Graphics;->option(Landroid/app/Activity;ILjava/lang/String;Z)Landroid/widget/RadioButton;

    move-result-object v9

    invoke-virtual {v2, v9}, Landroid/widget/RadioGroup;->addView(Landroid/view/View;)V

    .line 121
    add-int/lit8 v8, v8, 0x1

    goto :goto_3

    .line 125
    :cond_5
    invoke-virtual {v5, v2}, Landroid/widget/LinearLayout;->addView(Landroid/view/View;)V

    .line 127
    array-length v4, v3

    sub-int/2addr v4, v6

    aget-object v3, v3, v4

    invoke-virtual {v3}, Ljava/lang/Integer;->intValue()I

    move-result v3

    .line 128
    new-instance v4, Landroid/widget/ScrollView;

    invoke-direct {v4, v0}, Landroid/widget/ScrollView;-><init>(Landroid/content/Context;)V

    .line 129
    invoke-virtual {v4, v5}, Landroid/widget/ScrollView;->addView(Landroid/view/View;)V

    .line 130
    new-instance v5, Landroid/app/AlertDialog$Builder;

    invoke-direct {v5, v0}, Landroid/app/AlertDialog$Builder;-><init>(Landroid/content/Context;)V

    .line 131
    const-string v0, "Graphics"

    invoke-virtual {v5, v0}, Landroid/app/AlertDialog$Builder;->setTitle(Ljava/lang/CharSequence;)Landroid/app/AlertDialog$Builder;

    move-result-object v0

    .line 132
    invoke-virtual {v0, v4}, Landroid/app/AlertDialog$Builder;->setView(Landroid/view/View;)Landroid/app/AlertDialog$Builder;

    move-result-object v0

    .line 133
    const/high16 v4, 0x1040000

    const/4 v5, 0x0

    invoke-virtual {v0, v4, v5}, Landroid/app/AlertDialog$Builder;->setNegativeButton(ILandroid/content/DialogInterface$OnClickListener;)Landroid/app/AlertDialog$Builder;

    move-result-object v0

    new-instance v4, Lcom/trendy/ddapp/Graphics$2;

    invoke-direct {v4, v7, v2, v3, v1}, Lcom/trendy/ddapp/Graphics$2;-><init>(Landroid/widget/RadioGroup;Landroid/widget/RadioGroup;ILandroid/content/SharedPreferences;)V

    .line 134
    const v1, 0x104000a

    invoke-virtual {v0, v1, v4}, Landroid/app/AlertDialog$Builder;->setPositiveButton(ILandroid/content/DialogInterface$OnClickListener;)Landroid/app/AlertDialog$Builder;

    move-result-object v0

    .line 143
    invoke-virtual {v0}, Landroid/app/AlertDialog$Builder;->show()Landroid/app/AlertDialog;

    .line 144
    return-void
.end method
