.class Lcom/trendy/ddapp/Graphics$2;
.super Ljava/lang/Object;
.source "Graphics.java"

# interfaces
.implements Landroid/content/DialogInterface$OnClickListener;


# annotations
.annotation system Ldalvik/annotation/EnclosingMethod;
    value = Lcom/trendy/ddapp/Graphics;->show(Landroid/app/Activity;)V
.end annotation

.annotation system Ldalvik/annotation/InnerClass;
    accessFlags = 0x0
    name = null
.end annotation


# instance fields
.field final synthetic val$p:Landroid/content/SharedPreferences;

.field final synthetic val$rates:Landroid/widget/RadioGroup;

.field final synthetic val$scales:Landroid/widget/RadioGroup;

.field final synthetic val$top:I


# direct methods
.method constructor <init>(Landroid/widget/RadioGroup;Landroid/widget/RadioGroup;ILandroid/content/SharedPreferences;)V
    .locals 0
    .annotation system Ldalvik/annotation/Signature;
        value = {
            "()V"
        }
    .end annotation

    .line 131
    iput-object p1, p0, Lcom/trendy/ddapp/Graphics$2;->val$scales:Landroid/widget/RadioGroup;

    iput-object p2, p0, Lcom/trendy/ddapp/Graphics$2;->val$rates:Landroid/widget/RadioGroup;

    iput p3, p0, Lcom/trendy/ddapp/Graphics$2;->val$top:I

    iput-object p4, p0, Lcom/trendy/ddapp/Graphics$2;->val$p:Landroid/content/SharedPreferences;

    invoke-direct {p0}, Ljava/lang/Object;-><init>()V

    return-void
.end method


# virtual methods
.method public onClick(Landroid/content/DialogInterface;I)V
    .locals 2

    .line 134
    iget-object p1, p0, Lcom/trendy/ddapp/Graphics$2;->val$scales:Landroid/widget/RadioGroup;

    invoke-virtual {p1}, Landroid/widget/RadioGroup;->getCheckedRadioButtonId()I

    move-result p1

    iget-object p2, p0, Lcom/trendy/ddapp/Graphics$2;->val$rates:Landroid/widget/RadioGroup;

    invoke-virtual {p2}, Landroid/widget/RadioGroup;->getCheckedRadioButtonId()I

    move-result p2

    .line 135
    if-ltz p2, :cond_0

    iget v0, p0, Lcom/trendy/ddapp/Graphics$2;->val$top:I

    if-ne p2, v0, :cond_1

    :cond_0
    const/4 p2, 0x0

    .line 136
    :cond_1
    iget-object v0, p0, Lcom/trendy/ddapp/Graphics$2;->val$p:Landroid/content/SharedPreferences;

    invoke-interface {v0}, Landroid/content/SharedPreferences;->edit()Landroid/content/SharedPreferences$Editor;

    move-result-object v0

    if-gez p1, :cond_2

    const/16 p1, 0x64

    :cond_2
    const-string v1, "scale"

    invoke-interface {v0, v1, p1}, Landroid/content/SharedPreferences$Editor;->putInt(Ljava/lang/String;I)Landroid/content/SharedPreferences$Editor;

    move-result-object p1

    const-string v0, "fps"

    invoke-interface {p1, v0, p2}, Landroid/content/SharedPreferences$Editor;->putInt(Ljava/lang/String;I)Landroid/content/SharedPreferences$Editor;

    move-result-object p1

    invoke-interface {p1}, Landroid/content/SharedPreferences$Editor;->apply()V

    .line 137
    invoke-static {p2}, Lcom/trendy/ddapp/Graphics;->access$102(I)I

    .line 138
    return-void
.end method
