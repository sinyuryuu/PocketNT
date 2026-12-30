// OpenGL as it was before shaders: glBegin, matrices, lists, light, fog, and what pictures do to colors.
#include <windows.h>

#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>

static void look(const char* what, int x, int y) {
    BYTE p[4] = {1, 2, 3, 4};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    // GPUs round differently: in steps of 1/31.
    for (BYTE& v : p) v = BYTE((v * 31 + 127) / 255);
    printf("%s: %d %d %d %d\n", what, p[0], p[1], p[2], p[3]);
}
static void fresh() {  // one unit is a pixel, from the lowest row
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION), glLoadIdentity(), glOrtho(0, 200, 0, 100, -10, 10);
    glMatrixMode(GL_MODELVIEW), glLoadIdentity();
    glColor3f(1, 1, 1);
}
static void square(float x, float y, float s) {
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0), glVertex2f(x, y), glTexCoord2f(1, 0), glVertex2f(x + s, y), glTexCoord2f(1, 1), glVertex2f(x + s, y + s), glTexCoord2f(0, 1), glVertex2f(x, y + s);
    glEnd();
}
static void none(const char* what) { if (const GLenum e = glGetError()) printf("%s: error %x\n", what, e); }

static void vertices() {
    fresh();
    glColor3ub(255, 0, 0);
    square(10, 10, 20);
    glPushMatrix(), glTranslatef(100, 0, 0), glColor4f(0, 1, 0, 1), square(10, 10, 20), glPopMatrix();
    glPushMatrix(), glTranslated(100, 50, 0), glRotatef(90, 0, 0, 1), glScalef(2, 1, 1), glColor3f(0, 0, 1), square(0, 0, 10), glPopMatrix();
    look("red", 20, 20), look("moved, green", 120, 20), look("turned, blue", 95, 65), look("beside it", 105, 55);
    float m[16];
    glTranslatef(1, 2, 3), glGetFloatv(GL_MODELVIEW_MATRIX, m);
    printf("matrix: %g %g %g %g\n", m[12], m[13], m[14], m[15]);
    fresh();
    glShadeModel(GL_FLAT);
    glBegin(GL_TRIANGLES);
    glColor3f(1, 0, 0), glVertex2i(0, 0), glColor3f(0, 1, 0), glVertex2i(50, 0), glColor3f(0, 0, 1), glVertex2i(0, 50);
    glEnd();
    look("flat, the last corner's", 10, 10);
    glShadeModel(GL_SMOOTH);
    glColor3f(1, 1, 0), glRectf(100, 0, 150, 50), look("rectangle", 125, 25);
    glBegin(GL_LINES), glVertex2f(0, 80.5f), glVertex2f(200, 80.5f), glEnd(), look("line", 100, 80);
    const float at[] = {10, 60, 30, 60, 30, 75, 10, 75};
    const BYTE colors[] = {0, 255, 255, 255, 0, 255, 255, 255, 0, 255, 255, 255, 0, 255, 255, 255};
    glEnableClientState(GL_VERTEX_ARRAY), glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, at), glColorPointer(4, GL_UNSIGNED_BYTE, 0, colors);
    glDrawArrays(GL_QUADS, 0, 4), look("arrays", 20, 65);
    glTranslatef(40, 0, 0);
    glBegin(GL_QUADS);
    for (int i = 0; i < 4; ++i) glArrayElement(i);
    glEnd(), look("one by one", 60, 65);
    const BYTE order[] = {3, 2, 1, 0};
    glTranslatef(40, 0, 0), glDrawElements(GL_QUADS, 4, GL_UNSIGNED_BYTE, order), look("by index", 100, 65);
    glDisableClientState(GL_VERTEX_ARRAY), glDisableClientState(GL_COLOR_ARRAY);
    none("vertices");
}

static void lists() {
    fresh();
    const GLuint l = glGenLists(3);
    glNewList(l, GL_COMPILE);
    glColor3f(1, 0, 1);
    for (int i = 0; i < 3; ++i) square(float(i) * 20, 0, 10);
    glEndList();
    look("nothing yet", 5, 5);
    glNewList(l + 1, GL_COMPILE), glTranslatef(0, 30, 0), glCallList(l), glEndList();
    glCallList(l), glCallList(l + 1);
    look("first", 5, 5), look("third", 45, 5), look("between", 15, 5), look("list in a list", 45, 35);
    float now[4];
    glGetFloatv(GL_CURRENT_COLOR, now), printf("color after it: %g %g %g\n", now[0], now[1], now[2]);
    const BYTE names[] = {1, 0};
    glLoadIdentity(), glTranslatef(100, 0, 0), glListBase(l), glCallLists(2, GL_UNSIGNED_BYTE, names), glListBase(0), look("by names", 105, 35);
    printf("lists: %d %d\n", glIsList(l), glIsList(l + 7));
    glDeleteLists(l, 3), printf("deleted: %d\n", glIsList(l));
    none("lists");
}

static void colors() {
    fresh();
    const BYTE four[] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 0, 255, 255, 255, 128};
    GLuint t;
    glGenTextures(1, &t), glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST), glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, four);
    glEnable(GL_TEXTURE_2D);
    glColor3f(0.5f, 0.5f, 0.5f), square(0, 0, 40);
    look("half red", 10, 10), look("half green", 30, 10), look("half white", 30, 30);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glEnable(GL_ALPHA_TEST), glAlphaFunc(GL_GREATER, 0.5f), square(50, 0, 40), glDisable(GL_ALPHA_TEST);
    look("replaced", 60, 10), look("alpha 0 is left out", 60, 30), look("alpha a half stays", 80, 30);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_DECAL), glColor3f(1, 1, 0), square(100, 0, 40), look("decal", 110, 30);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE), glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB, GL_ADD_SIGNED);
    glColor3f(0.75f, 0.25f, 0.5f), square(150, 0, 40), look("combined", 160, 10);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    // Coordinates from the place, moved by the picture's own matrix.
    const float s[] = {0.025f, 0, 0, 0}, r[] = {0, 0.025f, 0, 0};
    glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR), glTexGenfv(GL_S, GL_OBJECT_PLANE, s), glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR), glTexGenfv(GL_T, GL_OBJECT_PLANE, r);
    glEnable(GL_TEXTURE_GEN_S), glEnable(GL_TEXTURE_GEN_T);
    glColor3f(1, 1, 1), glRectf(0, 40, 40, 80), look("made coordinates", 10, 50);
    glMatrixMode(GL_TEXTURE), glTranslatef(0.5f, 0, 0), glMatrixMode(GL_MODELVIEW), glRectf(40, 40, 80, 80), look("moved by half", 50, 50);
    glMatrixMode(GL_TEXTURE), glLoadIdentity(), glMatrixMode(GL_MODELVIEW);
    glDisable(GL_TEXTURE_GEN_S), glDisable(GL_TEXTURE_GEN_T);
    // One of light alone, as text in games is.
    const BYTE alpha[] = {255, 255, 255, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, 2, 2, 0, GL_ALPHA, GL_UNSIGNED_BYTE, alpha), glColor3f(1, 0.5f, 0), glTexCoord2f(0, 0), glRectf(100, 50, 120, 70), look("alpha alone keeps the color", 110, 60);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, 2, 2, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, alpha), glRectf(130, 50, 150, 70), look("luminance", 140, 60);
    glDisable(GL_TEXTURE_2D);
    glDeleteTextures(1, &t);
    none("colors");
}

static void light() {
    fresh();
    const float ahead[] = {0, 0, 1, 0}, side[] = {1, 0, 0, 0}, red[] = {1, 0, 0, 1}, black[] = {0, 0, 0, 1}, white[] = {1, 1, 1, 1};
    glEnable(GL_LIGHTING), glEnable(GL_LIGHT0);
    glLightfv(GL_LIGHT0, GL_POSITION, ahead), glNormal3f(0, 0, 1);
    square(0, 0, 20), look("light from ahead", 10, 10);
    glLightfv(GL_LIGHT0, GL_POSITION, side), square(30, 0, 20), look("from the side", 40, 10);
    glLightfv(GL_LIGHT0, GL_POSITION, ahead), glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE, red), square(60, 0, 20), look("red material", 70, 10);
    glEnable(GL_COLOR_MATERIAL), glColor3f(0, 1, 0), square(90, 0, 20), look("the color as material", 100, 10), glDisable(GL_COLOR_MATERIAL);
    glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE, black), glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, white), glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 10);
    square(120, 0, 20), look("shine", 130, 10);
    glPushMatrix(), glScalef(0.5f, 0.5f, 0.5f), glEnable(GL_NORMALIZE), glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE, white), glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, black);
    square(0, 80, 40), look("normals of length one", 10, 50), glDisable(GL_NORMALIZE), glPopMatrix();
    glDisable(GL_LIGHTING), glDisable(GL_LIGHT0);
    const float blue[] = {0, 0, 1, 1};
    glEnable(GL_FOG), glFogi(GL_FOG_MODE, GL_LINEAR), glFogf(GL_FOG_START, 0), glFogf(GL_FOG_END, 10), glFogfv(GL_FOG_COLOR, blue);
    glColor3f(1, 0, 0), glPushMatrix(), glTranslatef(0, 0, -5), square(60, 40, 20), look("half in fog", 70, 50), glPopMatrix(), glDisable(GL_FOG);
    const double left[] = {-1, 0, 0, 120};
    glClipPlane(GL_CLIP_PLANE0, left), glEnable(GL_CLIP_PLANE0), square(100, 40, 40), glDisable(GL_CLIP_PLANE0);
    look("inside the plane", 110, 50), look("cut off", 130, 50);
    none("light");
}

static void kept() {
    fresh();
    glPushAttrib(GL_ALL_ATTRIB_BITS), glColor3f(0, 0, 1), glEnable(GL_BLEND), glEnable(GL_LIGHTING), glViewport(0, 0, 1, 1), glPopAttrib();
    square(0, 0, 20), look("all is back", 10, 10);
    printf("blend %d, light %d\n", glIsEnabled(GL_BLEND), glIsEnabled(GL_LIGHTING));
    const BYTE bits[] = {0xf0, 0, 0, 0, 0xf0, 0, 0, 0, 0x0f, 0, 0, 0, 0x0f, 0, 0, 0};
    glColor3f(0, 1, 0), glRasterPos2i(50, 10), glColor3f(1, 1, 1), glBitmap(8, 4, 0, 0, 10, 0, bits), glBitmap(8, 4, 0, 0, 10, 0, bits);
    look("bitmap", 51, 10), look("its gap", 51, 13), look("its other half", 55, 13), look("the next one", 61, 10);
    const BYTE pixels[] = {255, 0, 0, 0, 255, 0, 0, 0, 0, 0, 255, 255, 255, 255};
    glRasterPos2i(100, 10), glPixelZoom(5, 5), glDrawPixels(2, 2, GL_RGB, GL_UNSIGNED_BYTE, pixels), glPixelZoom(1, 1);
    look("pixels", 102, 12), look("second", 107, 12), look("upper row", 102, 17);
    glRasterPos2i(150, 10), glCopyPixels(100, 10, 10, 10, GL_COLOR), look("copied", 157, 12);
    // Letters, which Windows makes lists of.
    HDC dc = wglGetCurrentDC();
    const HGDIOBJ before = SelectObject(dc, GetStockObject(SYSTEM_FONT));
    printf("letters: %d\n", wglUseFontBitmapsA(dc, 'A', 26, 1000));
    SelectObject(dc, before);
    glRasterPos2i(10, 60), glListBase(1000 - 'A'), glCallLists(2, GL_UNSIGNED_BYTE, "HI"), glListBase(0);
    static BYTE all[30 * 20 * 4];
    glReadPixels(5, 55, 30, 20, GL_RGBA, GL_UNSIGNED_BYTE, all);
    int lit = 0;
    for (int i = 0; i < 600; ++i) lit += all[i * 4] > 128;
    printf("they are there: %d\n", lit > 20 && lit < 200);
    GLuint found[64] = {};
    glSelectBuffer(64, found), glRenderMode(GL_SELECT), glInitNames(), glPushName(0);
    glMatrixMode(GL_PROJECTION), glLoadIdentity(), glOrtho(0, 10, 0, 10, -10, 10), glMatrixMode(GL_MODELVIEW);
    glLoadName(7), square(5, 5, 20), glLoadName(8), square(50, 50, 20), glLoadName(9), square(-5, -5, 30);
    const int hits = glRenderMode(GL_RENDER);
    printf("under the mouse: %d, %u and %u\n", hits, found[3], found[7]);
    fresh();
    const float curve[2][2][3] = {{{0, 0, 0}, {0, 40, 0}}, {{40, 0, 0}, {40, 40, 0}}};
    glMap2f(GL_MAP2_VERTEX_3, 0, 1, 6, 2, 0, 1, 3, 2, &curve[0][0][0]), glEnable(GL_MAP2_VERTEX_3), glMapGrid2f(4, 0, 1, 4, 0, 1), glEvalMesh2(GL_FILL, 0, 4, 0, 4);
    glDisable(GL_MAP2_VERTEX_3), look("surface", 20, 20), look("outside it", 45, 20);
    none("kept");
}

// Shaders of the time, with OpenGL's own names in them.
static void shaders() {
#define GET(a, b) auto b = (PFNGL##a##PROC)wglGetProcAddress(#b); if (!b) return void(printf("no %s\n", #b))
    GET(CREATESHADER, glCreateShader); GET(SHADERSOURCE, glShaderSource); GET(COMPILESHADER, glCompileShader); GET(CREATEPROGRAM, glCreateProgram); GET(ATTACHSHADER, glAttachShader);
    GET(LINKPROGRAM, glLinkProgram); GET(USEPROGRAM, glUseProgram); GET(GETPROGRAMIV, glGetProgramiv); GET(GETUNIFORMLOCATION, glGetUniformLocation); GET(UNIFORM1I, glUniform1i);
    GET(MULTITEXCOORD2F, glMultiTexCoord2f); GET(ACTIVETEXTURE, glActiveTexture);
    fresh();
    const char* v = "varying vec3 n;\nvoid main() { n = gl_NormalMatrix * gl_Normal; gl_FrontColor = gl_Color * vec4(1.0, 0.5, 1.0, 1.0); gl_TexCoord[0] = gl_MultiTexCoord0; gl_Position = ftransform(); }\n";
    const char* f = "varying vec3 n; uniform sampler2D t;\nvoid main() { gl_FragColor = vec4(gl_Color.rg, n.z, 1.0) * texture2D(t, gl_TexCoord[0].st); }\n";
    const GLuint p = glCreateProgram(), a = glCreateShader(GL_VERTEX_SHADER), b = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(a, 1, &v, nullptr), glCompileShader(a), glAttachShader(p, a), glShaderSource(b, 1, &f, nullptr), glCompileShader(b), glAttachShader(p, b), glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok), printf("old shaders: %d\n", ok);
    const BYTE one[] = {255, 255, 255, 255}, half[] = {128, 128, 128, 255};
    GLuint t[2];
    glGenTextures(2, t);
    for (int i = 0; i < 2; ++i)
        glActiveTexture(GL_TEXTURE0 + i), glBindTexture(GL_TEXTURE_2D, t[i]), glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST), glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, i ? half : one);
    glUseProgram(p), glUniform1i(glGetUniformLocation(p, "t"), 1), glNormal3f(0, 0, 1), square(0, 0, 40), look("their color", 20, 20);
    glTranslatef(100, 0, 0), square(0, 0, 40), look("moved", 120, 20), glUseProgram(0);
    // Two pictures at once without shaders.
    glActiveTexture(GL_TEXTURE0), glEnable(GL_TEXTURE_2D), glActiveTexture(GL_TEXTURE1), glEnable(GL_TEXTURE_2D);
    glBegin(GL_TRIANGLES), glMultiTexCoord2f(GL_TEXTURE1, 0, 0), glVertex2i(0, 50), glVertex2i(80, 50), glVertex2i(0, 95), glEnd(), look("two pictures", 110, 60);
    glDisable(GL_TEXTURE_2D), glActiveTexture(GL_TEXTURE0), glDisable(GL_TEXTURE_2D);
    none("shaders");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSA c = {};
    c.lpfnWndProc = DefWindowProcA, c.hInstance = GetModuleHandleA(nullptr), c.lpszClassName = "old", c.style = CS_OWNDC;
    RegisterClassA(&c);
    HWND w = CreateWindowA("old", "old", WS_POPUP | WS_VISIBLE, 0, 0, 200, 100, nullptr, nullptr, c.hInstance, nullptr);
    HDC dc = GetDC(w);
    PIXELFORMATDESCRIPTOR p = {sizeof p, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    p.cDepthBits = 24, p.cStencilBits = 8;
    printf("format: %d\n", SetPixelFormat(dc, ChoosePixelFormat(dc, &p), &p));
    HGLRC r = wglCreateContext(dc);
    printf("current: %d, %s\n", wglMakeCurrent(dc, r), glGetString(GL_VENDOR));
    glClearColor(0, 0, 0, 1);
    vertices(), lists(), colors(), light(), kept(), shaders();
    printf("end: %x\n", glGetError());
    wglMakeCurrent(nullptr, nullptr), wglDeleteContext(r);
}
