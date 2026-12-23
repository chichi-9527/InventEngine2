

#include "EditorWindow.h"


#include <IGameModule.h>
#include <ILog.h>

#include <SlangShaderCompiler.h>

int main()
{
    INVENT::ILog::Init({"./Log", "editor"});
    
    EditorWindow& window = EditorWindow::Instance();
    window.InitWindow();
    window.Start();
    
    window.Terminate();
    
    getchar();
    return 0;
}
