#include "raylib.h"
#include <stdio.h>
#include "raymath.h"
#include "rlgl.h"
#include <time.h>
#include <float.h>
#include <stdlib.h>

#include "stb_image_write.h"

#define NOB_IMPLEMENTATION
#include "../nob.h"

// #define SHOW_DEBUG_BOUNDING_BOXES
#define MIN_WIDTH  30
#define MIN_HEIGHT 30
#define GESTURE_TEMPLATE_FILE "gesture_template.bin"

#define RESAMPLE_COUNT 30
#define MAX_GESTURE_VECTORS RESAMPLE_COUNT
#define MAX_GESTURE_TIME_FRACS RESAMPLE_COUNT

#define MIN(a, b) (a) < (b) ? (a) : (b)
#define MAX(a, b) (a) > (b) ? (a) : (b)

typedef enum {
    SHAPE_UP_LEFT,
    SHAPE_UP_MIDDLE,
    SHAPE_UP_RIGHT,
    SHAPE_DOWN_LEFT,
    SHAPE_DOWN_MIDDLE,
    SHAPE_DOWN_RIGHT,
    SHAPE_COUNT,
} Shape_Type;

typedef struct {
    Shape_Type type;
    int radius0;
    int radius1;
    Vector2 position;
    Rectangle rect;
    Rectangle original_rect;
    Color color;
    Vector2 p0, p1, p2;
    bool clicked;
    bool highlighted;
    bool selected_translate;
    bool selected_top_left;
    bool selected_top_right;
    bool selected_bottom_left;
    bool selected_bottom_right;
    RenderTexture2D target;
} Shape;

typedef struct {
    Shape *items;
    size_t count; 
    size_t capacity; 
} Shapes;

typedef struct {
    Shape_Type type;
    int radius0;
    int radius1;
    Vector2 position;
    Rectangle rect;
    Rectangle original_rect;
    Color color;
    Vector2 p0, p1, p2;
} Saved_Shape;

typedef enum {
    EDIT_MODE_NEW_SHAPE,
    EDIT_MODE_SELECT, // select mode substate
    EDIT_MODE_COUNT,
} Edit_Mode;

typedef enum {
    NEW_SHAPE_SUBSTATE_PREVIEW,
    NEW_SHAPE_SUBSTATE_GESTURE,
    NEW_SHAPE_SUBSTATE_LASSO, // TODO: naming no longer makes a lot of sense, since lasso is more of a select
    NEW_SHAPE_SUBSTATE_LINE_1,
    NEW_SHAPE_SUBSTATE_LINE_2,
} New_Shape_Substate;

typedef struct {
    Vector2 position;
    float timestamp;
    float time_fraction;
} Sample;

typedef struct {
    Sample *items;
    size_t count;
    size_t capacity;
} Samples;

typedef enum {
    GESTURE_UP_LEFT,
    GESTURE_UP_MIDDLE,
    GESTURE_UP_RIGHT,
    GESTURE_DOWN_LEFT,
    GESTURE_DOWN_MIDDLE,
    GESTURE_DOWN_RIGHT,
    GESTURE_COUNT,
} Gesture_Type;

typedef struct {Vector2 *items; size_t count; size_t capacity; } Vectors;

typedef struct {
    Gesture_Type type;
    Samples resamples;
    Vectors vectors;
} Draw_Gesture; // NOTE: Gesture conflicts with raylib :(

typedef struct {
    Gesture_Type type;
    uint32_t vector_count;
    Vector2 vectors[MAX_GESTURE_VECTORS];
    uint32_t time_fraction_count;
    float time_fractions[MAX_GESTURE_TIME_FRACS];
} Saved_Gesture;

typedef struct {
    bool match;
    Gesture_Type matched_gesture;
    Gesture_Type gesture_to_match;
} Stat;

static struct {
    Shapes shapes;
    Shape copied_shape;
    Shape last_highlighted_shape;
    Shape_Type preview_shape;
    Color preview_color;
    Edit_Mode edit_mode;
    New_Shape_Substate new_shape_substate;
    Vector2 line_start;      // initial mouse click
    Vector2 tri_second_vert; // secondary mouse click (specificallly only for triangles)
    size_t highlighted_shape_index;
    Texture translate_widget_texture;
    bool skip_preview;

    struct {
        Color color;
        int width, height;

        struct {
            Vector2 center;
            float radius;
            float value; // V in HSV
        } color_wheel;

    } panel;

    // assignment 3 additions
    Samples samples;
    bool lassoing;
    Vectors lasso;
    bool training;
    Gesture_Type gesture_training_index;
    Draw_Gesture current_gesture;
    Draw_Gesture gesture_templates[GESTURE_COUNT];
    // specifically for the gestures
    bool copy;
    bool cut;
    bool paste;
    bool delete;
    Texture gesture_textures[GESTURE_COUNT];

    struct {Stat *items; size_t count; size_t capacity;} stats;
} app = {0};

float get_path_length(Samples samples)
{
    float path_length = 0;

    for (size_t i = 1; i < samples.count; i++)
        path_length += Vector2Distance(samples.items[i].position, samples.items[i-1].position);

    return path_length;
}

float get_path_time(Samples samples)
{
    if (samples.count < 2) return 0.0f;
    return samples.items[samples.count - 1].timestamp - samples.items[0].timestamp;
}

bool penny_pincher(Samples *samples, Draw_Gesture *gesture, bool is_template)
{
    // Note: I'm going to use variables directly from the paper titled:
    // "Penny Pincher: A Blazing Fast, Highly Accurate $-Family Recognizer",
    // specifically the last page where the psuedocode is described */
    if (samples->count < 2 || samples->count < RESAMPLE_COUNT) return false;

    float I = get_path_length(*samples)/(RESAMPLE_COUNT - 1);
    float D = 0.0f;
    Sample prev = samples->items[0];
    da_append(&gesture->resamples, prev);

    for (size_t i = 1; i < samples->count; i++) {
        Vector2 diff = Vector2Subtract(samples->items[i].position, samples->items[i-1].position);
        float d = Vector2Length(diff);
        if ((D + d) >= I || i == samples->count - 1) {
            Sample q = {0};
            q.position = Vector2Add(samples->items[i-1].position, Vector2Scale(diff, (I-D)/d));
            Vector2 r = Vector2Subtract(q.position, prev.position);
            if (is_template) r = Vector2Normalize(r);
            D = 0;
            prev = q;
            da_append(&gesture->vectors, r);
            da_append(&gesture->resamples, q);

            if (i == samples->count - 1) {
                // on the last sample include the last point
                da_append(&gesture->resamples, samples->items[i]);
                r = Vector2Subtract(samples->items[i].position, prev.position);
                if (is_template) r = Vector2Normalize(r);
                da_append(&gesture->vectors, r);
                break;
            } else {
                // add blank sample to the end to make space for q
                Sample sample = {0};
                da_append(samples, sample);

                // we need to insert q in between i and i-1
                //  0 1 2 3 4 5 6 7
                // [a b c d e f g _]
                //    ^ ^         ^
                //    | i         j
                //   i-1
                for (size_t j = samples->count - 1; j >= i; j--)
                    samples->items[j] = (j == i) ? q : samples->items[j-1];
            }
        } else {
            D += d;
        }
    }

    printf("vectors and resamples count %zu\n", gesture->vectors.count);

    return true;
}

bool einstein_penny_pincher(Samples *samples, Draw_Gesture *gesture, bool is_template)
{
    // Note: this is my algorithm which builds on "Penny Pincher" with a time element
    if (samples->count < 2 || samples->count < RESAMPLE_COUNT) return false;

    float I = get_path_length(*samples)/(RESAMPLE_COUNT - 1);
    float D = 0.0f;
    float total_time = get_path_time(*samples);
    //float It = total_time/(RESAMPLE_COUNT - 1);
    float Dt = 0.0f;
    Sample prev = samples->items[0];
    da_append(&gesture->resamples, prev);

    float sum = 0;

    for (size_t i = 1; i < samples->count; i++) {
        Sample s0 = samples->items[i-1];
        Sample s1 = samples->items[i];

        Vector2 diff = Vector2Subtract(s1.position, s0.position);
        float d = Vector2Length(diff);
        float dt = s1.timestamp - s0.timestamp;
        float scale_factor   = (I-D)/d;
        float adjusted_time  = dt*scale_factor;
        //float time_fraction = (Dt + adjusted_time)/total_time;
        float time_fraction = (Dt + adjusted_time);
        //float time_fraction = (Dt + adjusted_time)/It;
        if ((D + d) >= I || i == samples->count - 1) {
            Sample q = {0};
            q.position  = Vector2Add(s0.position, Vector2Scale(diff, scale_factor));
            q.timestamp = s0.timestamp + adjusted_time;
            q.time_fraction = time_fraction;
            sum += time_fraction;

            //printf("time fraction %f\n", q.time_fraction);

            Vector2 r = Vector2Subtract(q.position, prev.position);
            if (is_template) r = Vector2Normalize(r);
            D = 0;
            Dt = 0;
            prev = q;
            da_append(&gesture->vectors, r);
            da_append(&gesture->resamples, q);

            if (i == samples->count - 1) {
                // on the last sample include the last point
                da_append(&gesture->resamples, samples->items[i]);
                r = Vector2Subtract(s1.position, prev.position);
                if (is_template) r = Vector2Normalize(r);
                da_append(&gesture->vectors, r);
                break;
            } else {
                // add blank sample to the end to make space for q
                Sample sample = {0};
                da_append(samples, sample);

                // we need to insert q in between i and i-1
                //  0 1 2 3 4 5 6 7
                // [a b c d e f g _]
                //    ^ ^         ^
                //    | i         j
                //   i-1
                for (size_t j = samples->count - 1; j >= i; j--)
                    samples->items[j] = (j == i) ? q : samples->items[j-1];
            }
        } else {
            D  += d;
            Dt += dt;
        }
    }

    printf("total time %f, sum time %f\n", total_time, sum);
    //printf("vectors and resamples count %zu\n", gesture->vectors.count);

    return true;
}

const char *gesture_type_to_str(Gesture_Type type)
{
    switch (type) {
    case GESTURE_UP_LEFT:     return "GESTURE_UP_LEFT";
    case GESTURE_UP_MIDDLE:   return "GESTURE_UP_MIDDLE";
    case GESTURE_UP_RIGHT:    return "GESTURE_UP_RIGHT";
    case GESTURE_DOWN_LEFT:   return "GESTURE_DOWN_LEFT";
    case GESTURE_DOWN_MIDDLE: return "GESTURE_DOWN_MIDDLE";
    case GESTURE_DOWN_RIGHT:  return "GESTURE_DOWN_RIGHT";
    default: UNREACHABLE("gesture type to str");
    }
}

const char *shape_type_to_str(Shape_Type type)
{
    switch (type) {
    case SHAPE_UP_LEFT:    return "up left";
    case SHAPE_UP_MIDDLE:  return "up middle";
    case SHAPE_UP_RIGHT:   return "up right";
    case SHAPE_DOWN_LEFT:  return "down left";
    case SHAPE_DOWN_MIDDLE:return "down middle";
    case SHAPE_DOWN_RIGHT: return "down right";
    default: UNREACHABLE("shape type to str");
    }
}

float rand_float()
{
    return rand()/(float)RAND_MAX;
}

Gesture_Type get_random_gesture()
{
    return rand_float()*GESTURE_COUNT;
}

void draw_side_panel()
{
    unsigned int tri_count = 64;
    float radius   = app.panel.color_wheel.radius;
    Vector2 center = app.panel.color_wheel.center;
    float value    = app.panel.color_wheel.value;

    // Begin rendering color wheel
    rlBegin(RL_TRIANGLES); {
        for (unsigned int i = 0; i < tri_count; i++) {
            float angle_offset = ((PI*2.0f)/(float)tri_count);
            float angle = angle_offset*(float)i;
            float angle_offset_calculated = ((float)i + 1)*angle_offset;
            Vector2 scale = (Vector2){ radius, radius };

            Vector2 offset = Vector2Multiply((Vector2){ sinf(angle), -cosf(angle) }, scale);
            Vector2 offset2 = Vector2Multiply((Vector2){ sinf(angle_offset_calculated), -cosf(angle_offset_calculated) }, scale);

            Vector2 position = Vector2Add(center, offset);
            Vector2 position2 = Vector2Add(center, offset2);

            float angle_non_radian = (angle/(2.0f*PI))*360.0f;
            float angle_non_radian_offset = (angle_offset/(2.0f*PI))*360.0f;

            Color currentColor = ColorFromHSV(angle_non_radian, 1.0f, 1.0f);
            Color offsetColor = ColorFromHSV(angle_non_radian + angle_non_radian_offset, 1.0f, 1.0f);

            rlColor4ub(currentColor.r, currentColor.g, currentColor.b, currentColor.a);
            rlVertex2f(position.x, position.y);
            rlColor4f(value, value, value, 1.0f);
            rlVertex2f(center.x, center.y);
            rlColor4ub(offsetColor.r, offsetColor.g, offsetColor.b, offsetColor.a);
            rlVertex2f(position2.x, position2.y);
        }
    } rlEnd();

    DrawCircleLinesV(center, radius, BLACK);
}

Shape create_shape(Shape_Type type)
{
    UNUSED(type);
    return (Shape){0};
#if 0
    // This version of the app doesn't actually support drawing shapes it's just for testing
    assert(0);

    Vector2 mouse_pos = GetMousePosition();
    float radius = Vector2Length(Vector2Subtract(mouse_pos, app.line_start));
    Shape shape = {
        .type = type,
        .color = app.preview_color,
        .rect = {
            .x = app.line_start.x,
            .y = app.line_start.y,
            .width  = mouse_pos.x - app.line_start.x,
            .height = mouse_pos.y - app.line_start.y,
        },
    };
    switch (type) {
    case SHAPE_SQUARE: {
        shape.rect.x -= radius*0.5*sqrt(2);
        shape.rect.y -= radius*0.5*sqrt(2);
        shape.rect.x += 0.5; // avoid shifting of preview shape when this reduces to an integer
        shape.rect.y += 0.5;
        shape.rect.width = radius*sqrt(2);
        shape.rect.height = radius*sqrt(2);
        shape.target = LoadRenderTexture(shape.rect.width, shape.rect.height);
        BeginTextureMode(shape.target); {
            ClearBackground(BLANK);
            DrawRectangle(0, 0, shape.rect.width, shape.rect.height, shape.color);
        } EndTextureMode();
    } break;
    case SHAPE_CIRCLE: {
        shape.radius0 = radius;
        shape.position = app.line_start;
        shape.rect = (Rectangle) {
            .x = app.line_start.x - radius,
            .y = app.line_start.y - radius,
            .width  = 2*radius,
            .height = 2*radius,
        };
        shape.rect.x += 0.5; // avoid shifting of preview shape when this reduces to an integer
        shape.rect.y += 0.5;
        shape.target = LoadRenderTexture(shape.rect.width, shape.rect.height);
        BeginTextureMode(shape.target); {
            ClearBackground(BLANK);
            Vector2 center = {
                .x = shape.rect.width/2,
                .y = shape.rect.height/2,
            };
            DrawCircleV(center, shape.radius0, shape.color);
        } EndTextureMode();
    } break;
    case SHAPE_TRIANGLE: {
        shape.p0 = app.line_start;
        shape.p1 = app.tri_second_vert;
        shape.p2 = mouse_pos;
        float min_x = MIN(MIN(shape.p0.x, shape.p1.x), shape.p2.x);
        float min_y = MIN(MIN(shape.p0.y, shape.p1.y), shape.p2.y);
        float max_x = MAX(MAX(shape.p0.x, shape.p1.x), shape.p2.x);
        float max_y = MAX(MAX(shape.p0.y, shape.p1.y), shape.p2.y);
        shape.rect = (Rectangle){
            .x = min_x,
            .y = min_y,
            .width  = max_x - min_x + 1,
            .height = max_y - min_y + 1,
        };
        shape.rect.x += 0.5; // avoid shifting of preview shape when this reduces to an integer
        shape.rect.y += 0.5;
        shape.target = LoadRenderTexture(shape.rect.width, shape.rect.height);
        BeginTextureMode(shape.target); {
            ClearBackground(BLANK);
            Vector2 rect_pos  = {shape.rect.x, shape.rect.y};
            Vector2 to_origin = Vector2Negate(rect_pos);
            Vector2 draw_p0 = Vector2Add(shape.p0, to_origin);
            Vector2 draw_p1 = Vector2Add(shape.p1, to_origin);
            Vector2 draw_p2 = Vector2Add(shape.p2, to_origin);
            DrawTriangle(draw_p0, draw_p1, draw_p2, shape.color);
        } EndTextureMode();
    } break;
    default: UNREACHABLE("shape unrecognized");
    }

    shape.original_rect = shape.rect; // bookkeeping

    return shape;
#endif
}

Shape create_shape_from_saved(Saved_Shape saved_shape)
{
    UNUSED(saved_shape);
    return (Shape){0};
#if 0
    // printf("shape type %d, shape color (%d, %d, %d, %d)\n", saved_shape.type,
    //         saved_shape.color.r, saved_shape.color.g, saved_shape.color.b, saved_shape.color.a);
    Shape shape = {
        .type = saved_shape.type,
        .radius0 = saved_shape.radius0,
        .radius1 = saved_shape.radius1,
        .position = saved_shape.position,
        .rect = saved_shape.rect,
        .original_rect = saved_shape.original_rect,
        .color = saved_shape.color,
        .p0 = saved_shape.p0,
        .p1 = saved_shape.p1,
        .p2 = saved_shape.p2,
    };
    // if (saved_shape.type == SHAPE_TRIANGLE) {
    //     printf("    p0 = {%f, %f}\n", shape.p0.x, shape.p0.y);
    //     printf("    p1 = {%f, %f}\n", shape.p1.x, shape.p1.y);
    //     printf("    p2 = {%f, %f}\n", shape.p2.x, shape.p2.y);
    //     printf("    rect x, y, width, height = %f, %f, %f, %f\n", shape.rect.x, shape.rect.y, shape.rect.width, shape.rect.height);
    // }
    switch (shape.type) {
    case SHAPE_SQUARE: {
        shape.target = LoadRenderTexture(shape.original_rect.width, shape.original_rect.height);
        BeginTextureMode(shape.target); {
            ClearBackground(BLANK);
            DrawRectangle(0, 0, shape.original_rect.width, shape.original_rect.height, shape.color);
        } EndTextureMode();
    } break;
    //case SHAPE_RECTANGLE: {
    //    shape.target = LoadRenderTexture(shape.original_rect.width, shape.original_rect.height);
    //    BeginTextureMode(shape.target); {
    //        ClearBackground(BLANK);
    //        DrawRectangle(0, 0, shape.original_rect.width, shape.original_rect.height, shape.color);
    //    } EndTextureMode();
    //} break;
    case SHAPE_CIRCLE: {
        shape.target = LoadRenderTexture(shape.original_rect.width, shape.original_rect.height);
        BeginTextureMode(shape.target); {
            ClearBackground(BLANK);
            Vector2 center = {
                .x = shape.original_rect.width/2,
                .y = shape.original_rect.height/2,
            };
            DrawCircleV(center, shape.radius0, shape.color);
        } EndTextureMode();
    } break;
    //case SHAPE_ELLIPSE: {
    //    shape.target = LoadRenderTexture(shape.original_rect.width, shape.original_rect.height);
    //    BeginTextureMode(shape.target); {
    //        ClearBackground(BLANK);
    //        Vector2 center = {
    //            .x = shape.original_rect.width/2,
    //            .y = shape.original_rect.height/2,
    //        };
    //        DrawEllipse(center.x, center.y, shape.radius0, shape.radius1, shape.color);
    //    } EndTextureMode();
    //} break;
    case SHAPE_TRIANGLE: {
        shape.target = LoadRenderTexture(shape.original_rect.width, shape.original_rect.height);
        BeginTextureMode(shape.target); {
            rlDisableBackfaceCulling();
            ClearBackground(BLANK);
            Vector2 rect_pos  = {shape.original_rect.x, shape.original_rect.y};
            Vector2 to_origin = Vector2Negate(rect_pos);
            Vector2 draw_p0 = Vector2Add(shape.p0, to_origin);
            Vector2 draw_p1 = Vector2Add(shape.p1, to_origin);
            Vector2 draw_p2 = Vector2Add(shape.p2, to_origin);
            DrawTriangle(draw_p0, draw_p1, draw_p2, shape.color);
        } EndTextureMode();
    } break;
    default: UNREACHABLE("shape unrecognized");
    }

    return shape;
#endif
}

void draw_shapes()
{
    for (size_t i = 0; i < app.shapes.count; i++) {
        Shape shape = app.shapes.items[i];

        DrawTexturePro(shape.target.texture,
                       (Rectangle){ 0, 0, shape.target.texture.width, -shape.target.texture.height },
                       (Rectangle){ shape.rect.x, shape.rect.y, shape.rect.width,  shape.rect.height },
                       (Vector2){0.0f, 0.0f}, 0, WHITE);
    }

    for (size_t i = 0; i < app.shapes.count; i++) {
        Shape shape = app.shapes.items[i];
        if (shape.clicked) {
            DrawRectangleLines(shape.rect.x, shape.rect.y, shape.rect.width, shape.rect.height,
                               shape.highlighted ? YELLOW : BLACK);
        }
    }
}

void draw_gesture_pattern(Texture texture)
{
    Rectangle source = {0, 0, texture.width, texture.height};
    Rectangle dest   = {GetScreenWidth()-400, 0, texture.width*0.2, texture.height*0.2};
    Vector2 origin   = {0.0f, 0.0f};
    DrawTexturePro(texture, source, dest, origin, 0, WHITE);
}

void draw_shape_preview()
{
#if 0
    if (app.edit_mode != EDIT_MODE_NEW_SHAPE) return;

    Color preview_color = app.preview_color;
    preview_color.a = 200; // give preview shape some transparency
    Vector2 mouse_pos = GetMousePosition();

    if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_LINE_1) {
        if (app.preview_shape == SHAPE_TRIANGLE) DrawLineV(app.line_start, mouse_pos, BLACK);

        DrawCircleV(app.line_start, 5, RED);

        float radius = Vector2Length(Vector2Subtract(mouse_pos, app.line_start));
        Rectangle rect = {
            .x = app.line_start.x,
            .y = app.line_start.y,
            .width  = mouse_pos.x - app.line_start.x,
            .height = mouse_pos.y - app.line_start.y,
        };
        if (app.preview_shape == SHAPE_SQUARE) {
            rect.x     -= radius*0.5*sqrt(2);
            rect.y     -= radius*0.5*sqrt(2);
            rect.width  = radius*sqrt(2);
            rect.height = radius*sqrt(2);
        }

        switch (app.preview_shape) {
        case SHAPE_SQUARE:
        case SHAPE_SMALL_SQUARE:
            DrawRectangleRec(rect, preview_color);
        break;
        case SHAPE_CIRCLE:
        case SHAPE_SMALL_CIRCLE:
            DrawCircle(app.line_start.x, app.line_start.y, radius, preview_color);
        break;
        case SHAPE_SMALL_TRIANGLE:
        case SHAPE_TRIANGLE:
            app.tri_second_vert = mouse_pos;
        break;
        default:
        }
    } else if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_LINE_2) {
        DrawTriangle(app.line_start, app.tri_second_vert, mouse_pos, preview_color);
        DrawLineV(app.line_start, mouse_pos, BLACK);
        DrawLineV(app.line_start, app.tri_second_vert, BLACK);
        DrawLineV(app.tri_second_vert, mouse_pos, BLACK);
        DrawCircleV(app.line_start, 5, RED);
        DrawCircleV(app.tri_second_vert, 5, RED);
    }
#endif
}

// returns the current preview color if not hovered over color wheel
Color get_hovered_color_wheel_color()
{
    Vector2 mouse_pos = GetMousePosition();
    Color color = app.preview_color;
    float radius   = app.panel.color_wheel.radius;
    Vector2 center = app.panel.color_wheel.center;
    float value    = app.panel.color_wheel.value;

    if (CheckCollisionPointCircle(mouse_pos, center, radius)) {
        Vector2 a = Vector2Subtract(mouse_pos, center);
        float sat = Vector2Length(a)/radius;
        a         = Vector2Normalize(a);
        Vector2 b = {1.0f, 0.0f};
        float dot = Vector2DotProduct(a, b);
        float hue = 0; // will be based on the angle inside of the color wheel [0, 360]
        if (dot >= 0) {
            if (mouse_pos.y <= center.y)
                hue = dot*90;
            else
                hue = (1.0 - dot)*90 + 90;
        } else {
            dot *= -1.0;
            if (mouse_pos.y <= center.y)
                hue = 270 + 90*(1.0 - dot);
            else
                hue = 180 + 90*dot;
        }
        color = ColorFromHSV(hue, sat, value);
    }

    return color;
}

void draw_shape_preview_icon()
{
#if 0
    Vector2 mouse_pos = GetMousePosition();
    Vector2 shape_icon = {mouse_pos.x + 25, mouse_pos.y - 10};
    Vector2 v0 = {0, 25};
    Vector2 v1 = {30, 0};
    Vector2 v2 = {15, -25};

    if (app.preview_shape == SHAPE_SMALL_TRIANGLE) {
        v0 = Vector2Scale(v0, 0.5);
        v1 = Vector2Scale(v1, 0.5);
        v2 = Vector2Scale(v2, 0.5);
    }
    Vector2 t0 = Vector2Add(shape_icon, v0);
    Vector2 t1 = Vector2Add(t0, v1);
    Vector2 t2 = Vector2Add(t0, v2);
    Color preview_color = get_hovered_color_wheel_color();

    if (app.edit_mode == EDIT_MODE_NEW_SHAPE && app.new_shape_substate == NEW_SHAPE_SUBSTATE_PREVIEW) {
        switch (app.preview_shape) {
        case SHAPE_SQUARE:
            DrawRectangle(shape_icon.x, shape_icon.y, 25, 25, preview_color);
        break;
        case SHAPE_SMALL_SQUARE:
            DrawRectangle(shape_icon.x, shape_icon.y, 12, 12, preview_color);
        break;
        case SHAPE_CIRCLE:
            DrawCircle(shape_icon.x + 13, shape_icon.y + 13, 13, preview_color);
        break;
        case SHAPE_SMALL_CIRCLE:
            DrawCircle(shape_icon.x + 13, shape_icon.y + 13, 5, preview_color);
        break;
        case SHAPE_TRIANGLE:
            DrawTriangle(t0, t1, t2, preview_color);
        break;
        case SHAPE_SMALL_TRIANGLE:
            DrawTriangle(t0, t1, t2, preview_color);
        break;
        default:
        }
    }
#endif
}

typedef struct {
    struct {
        Rectangle     top_left_bounding_box;
        Rectangle    top_right_bounding_box;
        Rectangle  bottom_left_bounding_box;
        Rectangle bottom_right_bounding_box;
    } scale;
    Rectangle translate_bounding_box;
} Edit_Widget_Info;

Edit_Widget_Info get_highlighted_shape_edit_widget_info()
{
    Edit_Widget_Info widget_info = {0};
    Shape shape = {0};
    bool found_highlighted = false;
    for (size_t i = 0; i < app.shapes.count; i++) {
        shape = app.shapes.items[i];
        if (shape.highlighted) {
            found_highlighted = true;
            break;
        }
    }

    static bool once = false;
    if (!found_highlighted) {
        if (!once) {
            printf("WARNING: failed to find highlighted shape necessary for widget info\n");
            once = true;
        }
        return widget_info;
    }

    // calculate bounding boxes for edit widget info
    int side = MIN_WIDTH;
    widget_info.scale.top_left_bounding_box     = (Rectangle){shape.rect.x                          , shape.rect.y, side, side};
    widget_info.scale.top_right_bounding_box    = (Rectangle){shape.rect.x - side + shape.rect.width, shape.rect.y, side, side};
    widget_info.scale.bottom_left_bounding_box  = (Rectangle){shape.rect.x                          , shape.rect.y + shape.rect.height - side, side, side};
    widget_info.scale.bottom_right_bounding_box = (Rectangle){shape.rect.x - side + shape.rect.width, shape.rect.y + shape.rect.height - side, side, side};
    widget_info.translate_bounding_box = (Rectangle){
        shape.rect.x + shape.rect.width/2  - app.translate_widget_texture.width/2,
        shape.rect.y + shape.rect.height/2 - app.translate_widget_texture.height/2,
        app.translate_widget_texture.width,
        app.translate_widget_texture.width,
    };

    return widget_info;
}

void draw_highlighted_shape_edit_widgets()
{
    Edit_Widget_Info widget_info = get_highlighted_shape_edit_widget_info();

    Rectangle t = widget_info.translate_bounding_box;
    DrawTexture(app.translate_widget_texture, t.x, t.y, WHITE);
    DrawRectangleRec(widget_info.scale.top_left_bounding_box,     BLACK);
    DrawRectangleRec(widget_info.scale.top_right_bounding_box,    BLACK);
    DrawRectangleRec(widget_info.scale.bottom_left_bounding_box,  BLACK);
    DrawRectangleRec(widget_info.scale.bottom_right_bounding_box, BLACK);

#ifdef SHOW_DEBUG_BOUNDING_BOXES
    // bounding box for scaling widgets
    DrawRectangleLinesEx(widget_info.scale.top_left_bounding_box,     1.0, RED);
    DrawRectangleLinesEx(widget_info.scale.top_right_bounding_box,    1.0, RED);
    DrawRectangleLinesEx(widget_info.scale.bottom_left_bounding_box,  1.0, RED);
    DrawRectangleLinesEx(widget_info.scale.bottom_right_bounding_box, 1.0, RED);

    // bounding box for translate widget
    DrawRectangleLinesEx(widget_info.translate_bounding_box, 1.0, RED);
#endif // SHOW_DEBUG_BOUNDING_BOXES
}

void deselect_all_edit_widgets(Shape *shape)
{
    shape->selected_translate    = false;
    shape->selected_top_left     = false;
    shape->selected_top_right    = false;
    shape->selected_bottom_left  = false;
    shape->selected_bottom_right = false;
}

float score(Draw_Gesture gesture_template, Draw_Gesture gesture)
{
    float score = 0;
    
    size_t count = MIN(gesture_template.vectors.count, gesture.vectors.count);

    for (size_t i = 0; i < count; i++)
        score += Vector2DotProduct(gesture_template.vectors.items[i], gesture.vectors.items[i]);
    return score;
}

float score_einstein(Draw_Gesture gesture_template, Draw_Gesture gesture)
{
    float score = 0;
    
    size_t count = MIN(gesture_template.vectors.count, gesture.vectors.count);

    for (size_t i = 0; i < count; i++) {
        Vector2 a              = gesture_template.vectors.items[i];
        Vector2 b              = gesture.vectors.items[i];
        float time_frac_a      = gesture_template.resamples.items[i].time_fraction;
        float time_frac_b      = gesture.resamples.items[i].time_fraction;
        float time_score = 1.0 - fabsf(time_frac_a - time_frac_b);
        score += Vector2DotProduct(a, b)*time_score;
    }
    return score;
}

void configure_ui()
{
    app.panel.color      = GRAY;
    app.panel.width      = 125;
    app.panel.height     = GetScreenHeight();
    app.panel.color_wheel.value  = 1.0;
    app.panel.color_wheel.radius = 55.0f;
    app.panel.color_wheel.center = (Vector2){app.panel.width/2.0f, app.panel.width/2.0f};
    app.translate_widget_texture  = LoadTexture("assets/translate_32x32.png");
    app.preview_color = BLUE; // default preview color
}

void configure_app()
{
    for (size_t i = 0; i < GESTURE_COUNT; i++) {
        app.gesture_textures[i] = LoadTexture(TextFormat("assets/pattern%d.png", i));
    }

    configure_ui();
    app.gesture_training_index = GESTURE_COUNT-1; // start on last gesture

    /* try to load gesture template file */
    String_Builder sb = {0};
    if (read_entire_file(GESTURE_TEMPLATE_FILE, &sb)) {
        Saved_Gesture saved_templates[GESTURE_COUNT] = {0};
        if (sb.count == sizeof(saved_templates)) {
            memcpy(saved_templates, sb.items, sb.count);
            for (size_t i = 0; i < GESTURE_COUNT; i++) {
                app.gesture_templates[i].type = saved_templates[i].type;
                for (size_t j = 0; j < saved_templates[i].vector_count && j < MAX_GESTURE_VECTORS; j++) {
                    Vector2 v = saved_templates[i].vectors[j];
                    da_append(&app.gesture_templates[i].vectors, v);
                }
                //printf("%s\n", gesture_type_to_str(i));
                for (size_t j = 0; j < saved_templates[i].time_fraction_count && j < MAX_GESTURE_TIME_FRACS; j++) {
                    float time_fraction = saved_templates[i].time_fractions[j];
                    Sample s = {.time_fraction = time_fraction};
                    //printf("    time_frac %f\n", time_fraction);
                    da_append(&app.gesture_templates[i].resamples, s);
                }
            }
            printf("successfully loaded template from %s\n", GESTURE_TEMPLATE_FILE);
        } else {
            printf("loaded template `%s` file, but the size was unexpected %zu\n", GESTURE_TEMPLATE_FILE, sb.count);
        }
    }
    sb_free(sb);
}

typedef struct {
    Vector2 origin;
    Vector2 direction;
} Ray_2D;

typedef struct {
    Vector2 a;
    Vector2 b;
} Segment_2D;

bool ray_segment_intersects(Ray_2D ray, Segment_2D segment, Vector2 *intersection)
{
    // source: https://rootllama.wordpress.com/2014/06/20/ray-line-segment-intersection-test-in-2d/
    Vector2 v1 = Vector2Subtract(ray.origin, segment.a);
    Vector2 v2 = Vector2Subtract(segment.b, segment.a);
    Vector2 v3 = (Vector2){-ray.direction.y, ray.direction.x};

    float t1 = (v2.x*v1.y - v2.y*v1.x)/Vector2DotProduct(v2, v3);
    float t2 = Vector2DotProduct(v1, v3)/Vector2DotProduct(v2, v3);

    if (!(t1 >= 0 && 0 <= t2 && t2 <= 1)) return false;

    Vector2 result = Vector2Add(ray.origin, Vector2Scale(ray.direction, t1));
    *intersection = result;

    return true;
}

bool shape_inside_lasso(Shape shape)
{
    Vector2 shape_center = (Vector2){
        .x = shape.rect.x + shape.rect.width/2.0f,
        .y = shape.rect.y + shape.rect.height/2.0f,
    };
    size_t intersection_count = 0;
    Ray_2D ray = {.origin = shape_center, .direction = {0, 1000}};
    for (size_t i = 0; i < app.lasso.count; i++) {
        Vector2 intersection = {0};
        size_t prev_idx = i == 0 ? app.lasso.count - 1 : i - 1;
        Segment_2D segment = {app.lasso.items[prev_idx], app.lasso.items[i]};
        if (ray_segment_intersects(ray, segment, &intersection)) {
            intersection_count++;
        }
    }

    return intersection_count%2 != 0;
}

float lerp(float a, float b, float v)
{
    return (b - a)*v + a;
}

Color lerp_color(Color a, Color b, float v)
{
    return (Color) {
        .r = lerp(a.r, b.r, v),
        .g = lerp(a.g, b.g, v),
        .b = lerp(a.b, b.b, v),
        .a = lerp(a.a, b.a, v),
    };
}

Color plasma_color(float value)
{
    //     0   1   2   3   4   5   6   7
    //   |...|...|...|...|...|...|...|...|
    //  0.0                             1.0

    static Color lut[8] = {
        { 13,   8, 135, 255 },
        { 84,   2, 163, 255 },
        { 139, 10, 165, 255 },
        { 185, 50, 137, 255 },
        { 219, 92, 104, 255 },
        { 244, 136, 73, 255 },
        { 254, 188, 43, 255 },
        { 240, 249, 33, 255 },
    };

    if (value == 1.0f) return lut[7];

    float scaled = 7.0f*value;
    int idx0 = (int)scaled;
    int idx1 = idx0 + 1;
    float v = scaled - (float)idx0;
    return lerp_color(lut[idx0], lut[idx1], v);
}

Color viridis_color(float value)
{
    //     0   1   2   3   4   5   6   7
    //   |...|...|...|...|...|...|...|...|
    //  0.0                             1.0

    static Color lut[8] = {
        { 68, 1, 84, 255 },
        { 70, 50, 127, 255 },
        { 54, 92, 141, 255 },
        { 39, 127, 142, 255 },
        { 31, 161, 135, 255 },
        { 74, 194, 109, 255 },
        { 159, 218, 58, 255 },
        { 253, 231, 37, 255 },
    };

    if (value == 1.0f) return lut[7];

    float scaled = 7.0f*value;
    int idx0 = (int)scaled;
    int idx1 = idx0 + 1;
    float v = scaled - (float)idx0;
    return lerp_color(lut[idx0], lut[idx1], v);
}

enum {
    STUDY_STATE_PRACTICE,
    STUDY_STATE_TESTING,
    STUDY_STATE_DONE,
    STUDY_STATE_COUNT,
} study_state = 0;

void draw_text_centered(const char *text, int x, int y)
{
    int font_size = 42;
    int width = MeasureText(text, font_size);
    DrawText(text, x - width/2, y-font_size/2, font_size, BLACK);
}

#define TEST_COUNT 50

int main(int argc, char **argv)
{
    const int width  = 800;
    const int height = 600;
    SetTraceLogLevel(LOG_ERROR);
    InitWindow(width, height, "Minimal Shapes");
    configure_app();

    String_Builder sb = {0};

    if (argc > 1) {
        const char *save_file = argv[1];
        if (!read_entire_file(save_file, &sb)) {
            printf("ERROR failed to load %s\n", save_file);
        } else {
            Saved_Shape *saved_shapes = (Saved_Shape *)sb.items;
            size_t saved_shape_count = sb.count/sizeof(Saved_Shape);
            for (size_t i = 0; i < saved_shape_count; i++) {
                da_append(&app.shapes, create_shape_from_saved(saved_shapes[i]));
            }
        }
    }

    struct {
        Shape **items;
        size_t count;
        size_t capacity;
    } clicked_shapes = {0};

    Gesture_Type gesture_to_match = 0;
    app.new_shape_substate = NEW_SHAPE_SUBSTATE_GESTURE;
    bool matched_correctly = true;

    while(!WindowShouldClose()) {
        Vector2 mouse_pos = GetMousePosition();
        bool on_color_wheel = CheckCollisionPointCircle(mouse_pos, app.panel.color_wheel.center, app.panel.color_wheel.radius);
        bool on_canvas = !on_color_wheel;

        on_canvas = true; // always on canvas because we don't have color wheel

        float wheel = GetMouseWheelMove();

        if (IsKeyPressed(KEY_SPACE)) {
            if (study_state != STUDY_STATE_TESTING) {
                study_state = (study_state + 1)%STUDY_STATE_COUNT;
                if (study_state == STUDY_STATE_TESTING) app.stats.count = 0;

            }
        }
        if (IsKeyPressed(KEY_T) && !IsKeyDown(KEY_LEFT_CONTROL)) {
            app.training = true;
            app.gesture_training_index = (app.gesture_training_index + 1)%GESTURE_COUNT;
            printf("ready to train %s\n", gesture_type_to_str(app.gesture_training_index));
        }
        if (IsKeyPressed(KEY_T) && IsKeyDown(KEY_LEFT_CONTROL)) {
            String_Builder sb = {0};
            Saved_Gesture saved_templates[GESTURE_COUNT] = {0};
            da_resize(&sb, sizeof(saved_templates));
            for (size_t i = 0; i < GESTURE_COUNT; i++) {
                Draw_Gesture g = app.gesture_templates[i];
                saved_templates[i].type = g.type;
                saved_templates[i].vector_count = (uint32_t)g.vectors.count;
                for (size_t j = 0; j < g.vectors.count; j++) {
                    saved_templates[i].vectors[j] = g.vectors.items[j];
                }
                saved_templates[i].time_fraction_count = (uint32_t)g.resamples.count;
                for (size_t j = 0; j < g.resamples.count; j++) {
                    saved_templates[i].time_fractions[j] = g.resamples.items[j].time_fraction;
                }

            }
            memcpy(sb.items, saved_templates, sb.count);
            if (!nob_write_entire_file(GESTURE_TEMPLATE_FILE, sb.items, sb.count)) return 1;
            printf("saved template file %s\n", GESTURE_TEMPLATE_FILE);
            sb_free(sb);
        }

        if (IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE)) {
            app.edit_mode = EDIT_MODE_NEW_SHAPE;
            app.new_shape_substate = NEW_SHAPE_SUBSTATE_GESTURE;
            app.samples.count = 0;
        }
        if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT) && app.edit_mode != EDIT_MODE_SELECT) {
            app.edit_mode = EDIT_MODE_NEW_SHAPE;
            app.new_shape_substate = NEW_SHAPE_SUBSTATE_LASSO;
        }
        if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_GESTURE && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            if (app.training) {
                printf("trained template %s\n", gesture_type_to_str(app.gesture_training_index));
                Draw_Gesture *g = &app.gesture_templates[app.gesture_training_index];
                g->vectors.count = 0;
                g->resamples.count = 0;
                //penny_pincher(&app.samples, g, app.training);
                einstein_penny_pincher(&app.samples, g, app.training);

                if (app.gesture_training_index == GESTURE_UP_MIDDLE ||
                    app.gesture_training_index == GESTURE_UP_RIGHT) {
                    Draw_Gesture up_left_gesture = app.gesture_templates[GESTURE_UP_LEFT];
                    g->vectors = up_left_gesture.vectors; // memory leak, don't care
                }
                if (app.gesture_training_index == GESTURE_DOWN_MIDDLE ||
                    app.gesture_training_index == GESTURE_DOWN_RIGHT) {
                    Draw_Gesture down_left_gesture = app.gesture_templates[GESTURE_DOWN_LEFT];
                    g->vectors = down_left_gesture.vectors; // memory leak, don't care
                }

                app.training = false;

                //app.new_shape_substate = NEW_SHAPE_SUBSTATE_PREVIEW;
                app.samples.count = 0;
            } else {
                app.current_gesture.vectors.count = 0;
                app.current_gesture.resamples.count = 0;
                //penny_pincher(&app.samples, &app.current_gesture, app.training);
                einstein_penny_pincher(&app.samples, &app.current_gesture, app.training);

                float highest_score = -FLT_MAX;
                Gesture_Type gt = 0;
                for (int i = 0; i < GESTURE_COUNT; i++) {
                    //float s = score(app.gesture_templates[i], app.current_gesture);
                    float s = score_einstein(app.gesture_templates[i], app.current_gesture);
                    if (study_state != STUDY_STATE_PRACTICE)
                        printf("    score for %s is %f\n", gesture_type_to_str(i), s);
                    if (s > highest_score) {
                        highest_score = s;
                        gt = i;
                    }
                }

                //printf("chose gesture %s\n", gesture_type_to_str(gt));
                Gesture_Type matched_shape = gt;
                if (matched_shape == gesture_to_match) {
                    if (study_state != STUDY_STATE_PRACTICE) {
                        printf("Correct, shape %s\n", gesture_type_to_str(matched_shape));
                    }
                    matched_correctly = true;
                } else {
                    if (study_state != STUDY_STATE_PRACTICE) {
                        printf("Incorrect, shape %s, but matched %s\n",
                                gesture_type_to_str(gesture_to_match), gesture_type_to_str(matched_shape));
                    }
                    matched_correctly = false;
                }

                if (study_state == STUDY_STATE_TESTING) {
                    Stat stat = {
                        .match = matched_correctly,
                        .gesture_to_match = gesture_to_match,
                        .matched_gesture = matched_shape,
                    };
                    da_append(&app.stats, stat);
                    if (app.stats.count == TEST_COUNT) study_state = STUDY_STATE_DONE;
                    if (study_state == STUDY_STATE_DONE) {
                        int match_count = 0;
                        printf("printing data points\n");
                        for (size_t i = 0; i < app.stats.count; i++) {
                            Stat stat = app.stats.items[i];
                            if (stat.match) match_count++;
                            printf("%zu, match = %s, expected = %s, received = %s\n",
                                    i, stat.match ? "yes" : "no", gesture_type_to_str(stat.gesture_to_match),
                                    gesture_type_to_str(stat.matched_gesture));

                        }
                        printf("SCORE: %f%%\n", ((float)match_count)/TEST_COUNT*100.0f);
                    }
                }

                if (study_state == STUDY_STATE_TESTING) gesture_to_match = get_random_gesture();
                else                                    gesture_to_match = (gesture_to_match + 1)%GESTURE_COUNT;

#if 0
                if (on_canvas) {

                    switch (gt) {
                    case GESTURE_SQUARE:          app.preview_shape = SHAPE_SQUARE;         break;
                    case GESTURE_CIRCLE:          app.preview_shape = SHAPE_CIRCLE;         break;
                    case GESTURE_TRIANGLE:        app.preview_shape = SHAPE_TRIANGLE;       break;
                    case GESTURE_SMALL_SQUARE:    app.preview_shape = SHAPE_SMALL_SQUARE;   break;
                    case GESTURE_SMALL_CIRCLE:    app.preview_shape = SHAPE_SMALL_CIRCLE;   break;
                    case GESTURE_SMALL_TRIANGLE:  app.preview_shape = SHAPE_SMALL_TRIANGLE; break;
                    default: break; // if gesture wasn't a shape then don't do anything here
                    }
                }
#endif
                // TODO: handle case when we want to change the value of the color wheel
                //app.new_shape_substate = NEW_SHAPE_SUBSTATE_PREVIEW;
                app.samples.count = 0;
            }
        }
        if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_LASSO &&
            IsMouseButtonDown(MOUSE_BUTTON_LEFT) && !app.lassoing) {
            app.lassoing = true;
            app.lasso.count = 0;
        }
        if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_LASSO &&
            IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && app.lassoing) {
            app.lassoing = false;
            app.new_shape_substate = NEW_SHAPE_SUBSTATE_PREVIEW;
            clicked_shapes.count = 0;

            bool any_shapes_highlighted = false;
            for (size_t i = 0; i < app.shapes.count; i++) {
                if (shape_inside_lasso(app.shapes.items[i])) {
                    Shape *shape = &app.shapes.items[i];
                    if (shape->highlighted) any_shapes_highlighted = true;
                    shape->clicked = true;
                    da_append(&clicked_shapes, shape);
                }
            }
            if (!any_shapes_highlighted && clicked_shapes.count) {
                clicked_shapes.items[0]->highlighted = true;
                app.highlighted_shape_index = 0;
                app.last_highlighted_shape = *clicked_shapes.items[0];
            }
            if (clicked_shapes.count) app.edit_mode = EDIT_MODE_SELECT;

            app.lasso.count = 0;
        }

        /* only sample new mouse positions */
        if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_GESTURE && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            if (app.samples.count) {
                Vector2 last_pos = da_last(&app.samples).position;
                if (last_pos.x != mouse_pos.x || last_pos.y != mouse_pos.y) {
                    float t = GetTime();
                    Sample s = {.position = mouse_pos, .timestamp = t};
                    da_append(&app.samples, s);
                }
            } else {
                float t = GetTime();
                Sample s = {.position = mouse_pos, .timestamp = t};
                da_append(&app.samples, s);
            }
        }
        if (app.lassoing) {
            if (app.lasso.count) {
                Vector2 last = da_last(&app.lasso);
                if (last.x != mouse_pos.x || last.y != mouse_pos.y)
                    da_append(&app.lasso, mouse_pos);
            } else {
                da_append(&app.lasso, mouse_pos);
            }
        }

        if ((IsKeyPressed(KEY_X) && IsKeyDown(KEY_LEFT_CONTROL)) || app.cut) {
            // remove the highlighted shape from the list, but preserve order
            app.cut = false;
            size_t highlighted_idx = 0;
            bool highlighted_found = false;
            for (size_t i = 0; i < app.shapes.count; i++) {
                if (app.shapes.items[i].highlighted) {
                    highlighted_found = true;
                    highlighted_idx = i;
                    app.copied_shape = app.shapes.items[i];
                    break;
                }
            }
            if (highlighted_found) {
                for (size_t i = highlighted_idx + 1; i < app.shapes.count; i++)
                    app.shapes.items[i-1] = app.shapes.items[i];
                app.shapes.count--;
                app.edit_mode = EDIT_MODE_NEW_SHAPE;
                app.new_shape_substate = NEW_SHAPE_SUBSTATE_PREVIEW;
                clicked_shapes.count = 0;
            }
        }
        if ((IsKeyPressed(KEY_C) && IsKeyDown(KEY_LEFT_CONTROL)) || app.copy) {
            app.copy = false;
            bool found = false;
            for (size_t i = 0; i < app.shapes.count; i++) {
                if (app.shapes.items[i].highlighted) {
                    app.copied_shape = app.shapes.items[i];
                    found = true;
                    break;
                }
            }
            if (!found) app.copied_shape = app.last_highlighted_shape;
        }
        if ((IsKeyPressed(KEY_V) && IsKeyDown(KEY_LEFT_CONTROL)) || app.paste) {
            app.paste = false;
            Shape shape = app.copied_shape;
            shape.rect.x = mouse_pos.x;
            shape.rect.y = mouse_pos.y;
            shape.clicked = false;
            shape.highlighted = false;
            da_append(&app.shapes, shape);
        }
        if ((IsKeyPressed(KEY_DELETE) || IsKeyPressed(KEY_BACKSPACE)) || app.delete) {
            app.delete = false;
            /* NOTE that I'm not unloading the texture, but this should happen here.
             * For now, I'm not going to worry about it */
            // remove the highlighted shape from the list, but preserve order
            size_t highlighted_idx = 0;
            bool highlighted_found = false;
            for (size_t i = 0; i < app.shapes.count; i++) {
                if (app.shapes.items[i].highlighted) {
                    highlighted_found = true;
                    highlighted_idx = i;
                    break;
                }
            }
            if (highlighted_found) {
                for (size_t i = highlighted_idx + 1; i < app.shapes.count; i++)
                    app.shapes.items[i-1] = app.shapes.items[i];
                app.shapes.count--;
                app.edit_mode = EDIT_MODE_NEW_SHAPE;
                app.new_shape_substate = NEW_SHAPE_SUBSTATE_PREVIEW;
                clicked_shapes.count = 0;
            }
        }
        if (IsKeyPressed(KEY_N) && IsKeyDown(KEY_LEFT_CONTROL)) {
            app.edit_mode = EDIT_MODE_NEW_SHAPE;
            app.new_shape_substate = NEW_SHAPE_SUBSTATE_PREVIEW;
            app.shapes.count = 0;
            clicked_shapes.count = 0;
        }
        if (IsKeyPressed(KEY_S) && IsKeyDown(KEY_LEFT_CONTROL)) {
            String_Builder sb = {0};
            for (size_t i = 0; i < app.shapes.count; i++) {
                Saved_Shape saved_shape = {0};
                Shape shape = app.shapes.items[i];
                saved_shape.type     = shape.type;
                saved_shape.radius0  = shape.radius0;
                saved_shape.radius1  = shape.radius1;
                saved_shape.position = shape.position;
                saved_shape.rect     = shape.rect;
                saved_shape.original_rect = shape.original_rect;
                saved_shape.color    = shape.color;
                saved_shape.p0       = shape.p0;
                saved_shape.p1       = shape.p1;
                saved_shape.p2       = shape.p2;

                sb_append_buf(&sb, &saved_shape, sizeof(saved_shape));
            }

            if (sb.count) {
                time_t t = time(NULL);
                struct tm tm = *localtime(&t);
                const char *save_file = temp_sprintf("%d-%02d-%02d_%02d:%02d:%02d.bin",
                                                     tm.tm_year + 1900, tm.tm_mon + 1,
                                                     tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
                if (!write_entire_file(save_file, sb.items, sb.count)) return 1;
                else printf("saved %s (%zu bytes)\n", save_file, sb.count);

                const char *png_file = temp_sprintf("%d-%02d-%02d_%02d:%02d:%02d.png",
                                                    tm.tm_year + 1900, tm.tm_mon + 1,
                                                    tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
                Image image = LoadImageFromScreen();
                int force_comp = 4;
                int result = stbi_write_png(png_file, image.width, image.height, force_comp, image.data, 0);
                if (!result) {
                    printf("ERROR: failed to save %s\n", png_file);
                } else {
                    printf("saved image %s\n", png_file);
                }
                sb_free(sb);
            }
        }

        if (wheel != 0.0  && app.edit_mode == EDIT_MODE_NEW_SHAPE &&
            app.new_shape_substate == NEW_SHAPE_SUBSTATE_PREVIEW) {

            // if on canvs change preview shape, otherwise change the V in HSV
            if (on_canvas) {
                if (wheel < 0) app.preview_shape = (app.preview_shape + SHAPE_COUNT - 1)%SHAPE_COUNT;
                else           app.preview_shape = (app.preview_shape + 1)%SHAPE_COUNT;
            } else {
                if (wheel < 0) {
                    float nv = app.panel.color_wheel.value - 0.1;
                    app.panel.color_wheel.value = (nv < 0.0f) ? 0.0f : nv;
                } else {
                    float nv = app.panel.color_wheel.value + 0.1;
                    app.panel.color_wheel.value = (nv > 1.0f) ? 1.0f : nv;
                }
            }
        }
        if (on_color_wheel && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
            float nv = app.panel.color_wheel.value - 0.1;
            app.panel.color_wheel.value = (nv < 0.0f) ? 1.0f : nv;
        }

        /* handle color select */
        if (!on_canvas && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            app.edit_mode = EDIT_MODE_NEW_SHAPE;
            app.new_shape_substate = NEW_SHAPE_SUBSTATE_PREVIEW;
            app.preview_color = get_hovered_color_wheel_color();
            for (size_t i = 0; i < clicked_shapes.count; i++) {
                clicked_shapes.items[i]->highlighted = false;
                clicked_shapes.items[i]->clicked = false;
            }
            clicked_shapes.count = 0;
        }

        /* handle select mode */
        if (on_canvas && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && app.new_shape_substate == NEW_SHAPE_SUBSTATE_PREVIEW) {
            clicked_shapes.count = 0;
            for (size_t i = app.shapes.count; i > 0; i--) {
                Shape *shape = &app.shapes.items[i-1];
                if ((shape->clicked = CheckCollisionPointRec(mouse_pos, shape->rect))) {
                    da_append(&clicked_shapes, shape);
                } else {
                    shape->highlighted = false;
                }
            }
            Edit_Mode prev_mode = app.edit_mode;
            app.edit_mode = (clicked_shapes.count) ? EDIT_MODE_SELECT : EDIT_MODE_NEW_SHAPE;

            /* if we just changed to selcted, then skip drawing the preview shape this frame */
            if (app.edit_mode == EDIT_MODE_NEW_SHAPE && prev_mode == EDIT_MODE_SELECT) {
                app.skip_preview = true;
            }
        }

        // highlight at least one of the clicked shapes, if any
        bool any_shapes_highlighted = false;
        for (size_t i = 0; i < clicked_shapes.count; i++) {
            if (clicked_shapes.items[i]->highlighted) {
                any_shapes_highlighted = true;
                app.highlighted_shape_index = i;
            }
        }
        if (!any_shapes_highlighted && clicked_shapes.count) {
            clicked_shapes.items[0]->highlighted = true;
            app.highlighted_shape_index = 0;
            app.last_highlighted_shape = *clicked_shapes.items[0];
        }

        // if there are multiple clicked shapes use scroll wheel to switch movable shape (i.e. highlighted)
        if (app.edit_mode == EDIT_MODE_SELECT) {
            if (wheel != 0.0) {
                if (clicked_shapes.count) {
                    size_t count = clicked_shapes.count;
                    if (wheel < 0) app.highlighted_shape_index = (app.highlighted_shape_index + count - 1)%count;
                    else           app.highlighted_shape_index = (app.highlighted_shape_index + 1)%count;
                    for (size_t i = 0; i < clicked_shapes.count; i++) {
                        Shape *shape = clicked_shapes.items[i];
                        if (app.highlighted_shape_index == i) {
                            shape->highlighted = true;
                            app.last_highlighted_shape = *shape;
                        } else {
                            shape->highlighted = false;
                        }
                    }
                }
            } else if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
                if (clicked_shapes.count) {
                    size_t count = clicked_shapes.count;
                    app.highlighted_shape_index = (app.highlighted_shape_index + 1)%count;
                    for (size_t i = 0; i < clicked_shapes.count; i++) {
                        Shape *shape = clicked_shapes.items[i];
                        if (app.highlighted_shape_index == i) {
                            shape->highlighted = true;
                            app.last_highlighted_shape = *shape;
                        } else {
                            shape->highlighted = false;
                        }
                    }
                }
            }
        }

        /* handle resizing and translation */
        if (app.edit_mode == EDIT_MODE_SELECT && IsMouseButtonDown(MOUSE_BUTTON_LEFT) && on_canvas) {
            for (size_t i = 0; i < app.shapes.count; i++) {
                Shape *shape = &app.shapes.items[i];
                if (shape->highlighted) {
                    Edit_Widget_Info widget_info = get_highlighted_shape_edit_widget_info();

                    // first check to see if we are already selecting something
                    if (shape->selected_translate) {
                        shape->rect.x = mouse_pos.x - shape->rect.width/2;
                        shape->rect.y = mouse_pos.y - shape->rect.height/2;
                        continue;
                    } else if (shape->selected_top_left) {
                        float nx = mouse_pos.x - widget_info.scale.top_left_bounding_box.width/2;
                        float ny = mouse_pos.y - widget_info.scale.top_left_bounding_box.height/2;
                        float dx = shape->rect.x - nx;
                        float dy = shape->rect.y - ny;
                        float nw = shape->rect.width  + dx;
                        float nh = shape->rect.height + dy;
                        if (nw <= MIN_WIDTH || nh <= MIN_HEIGHT) continue;

                        shape->rect.x      = nx;
                        shape->rect.y      = ny;
                        shape->rect.width  = nw;
                        shape->rect.height = nh;
                        continue;
                    } else if (shape->selected_top_right) {
                        float nx = mouse_pos.x + widget_info.scale.top_right_bounding_box.width/2 - shape->rect.width;
                        float ny = mouse_pos.y - widget_info.scale.top_right_bounding_box.height/2;
                        float dx = nx - shape->rect.x;
                        float dy = shape->rect.y - ny;
                        float nw = shape->rect.width  + dx;
                        float nh = shape->rect.height + dy;
                        if (nw <= MIN_WIDTH || nh <= MIN_HEIGHT) continue;

                        shape->rect.y      = ny;
                        shape->rect.width  = nw;
                        shape->rect.height = nh;
                        continue;
                    } else if (shape->selected_bottom_left) {
                        float nx = mouse_pos.x - widget_info.scale.top_left_bounding_box.width/2;
                        float ny = mouse_pos.y + widget_info.scale.top_left_bounding_box.height/2 - shape->rect.height;
                        float dx = shape->rect.x - nx;
                        float dy = ny - shape->rect.y; // TODO: weird???
                        float nw = shape->rect.width  + dx;
                        float nh = shape->rect.height + dy;

                        if (nw <= MIN_WIDTH || nh <= MIN_HEIGHT) continue;
                        shape->rect.x      = nx;
                        shape->rect.width  = nw;
                        shape->rect.height = nh;
                        continue;
                    } else if (shape->selected_bottom_right) {
                        float nw = mouse_pos.x - shape->rect.x + widget_info.scale.bottom_right_bounding_box.width/2;
                        float nh = mouse_pos.y - shape->rect.y + widget_info.scale.bottom_right_bounding_box.height/2;
                        if (nw <= MIN_WIDTH || nh <= MIN_HEIGHT) continue;
                        shape->rect.width  = nw;
                        shape->rect.height = nh;
                        continue;
                    }

                    // if nothing was selected, then check for collision on one of the widgets
                    if (CheckCollisionPointRec(mouse_pos, widget_info.translate_bounding_box)) {
                        deselect_all_edit_widgets(shape);
                        shape->selected_translate = true;
                    } else if (CheckCollisionPointRec(mouse_pos, widget_info.scale.top_left_bounding_box)) {
                        deselect_all_edit_widgets(shape);
                        shape->selected_top_left = true;
                    } else if (CheckCollisionPointRec(mouse_pos, widget_info.scale.bottom_left_bounding_box)) {
                        deselect_all_edit_widgets(shape);
                        shape->selected_bottom_left = true;
                    } else if (CheckCollisionPointRec(mouse_pos, widget_info.scale.bottom_right_bounding_box)) {
                        deselect_all_edit_widgets(shape);
                        shape->selected_bottom_right = true;
                    } else if (CheckCollisionPointRec(mouse_pos, widget_info.scale.top_right_bounding_box)) {
                        deselect_all_edit_widgets(shape);
                        shape->selected_top_right = true;
                    }
                }
            }
        } else if (app.edit_mode == EDIT_MODE_SELECT && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            for (size_t i = 0; i < app.shapes.count; i++)
                deselect_all_edit_widgets(&app.shapes.items[i]);
        }

        // reset or cancel current shape draw
        if (app.edit_mode == EDIT_MODE_NEW_SHAPE && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT) &&
            app.new_shape_substate != NEW_SHAPE_SUBSTATE_GESTURE && app.new_shape_substate != NEW_SHAPE_SUBSTATE_LASSO) {
            app.new_shape_substate = NEW_SHAPE_SUBSTATE_PREVIEW;
        }

#if 0
        if (on_canvas && app.edit_mode == EDIT_MODE_NEW_SHAPE && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !app.skip_preview) {
            if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_PREVIEW) {
                app.line_start = mouse_pos;
                app.new_shape_substate = NEW_SHAPE_SUBSTATE_LINE_1;
            } else if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_LINE_1) {
                if (app.preview_shape == SHAPE_TRIANGLE) {
                    app.new_shape_substate = NEW_SHAPE_SUBSTATE_LINE_2;
                } else {
                    app.new_shape_substate = NEW_SHAPE_SUBSTATE_PREVIEW;
                    da_append(&app.shapes, create_shape(app.preview_shape));
                }
            } else if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_LINE_2) {
                app.new_shape_substate = NEW_SHAPE_SUBSTATE_PREVIEW;
                da_append(&app.shapes, create_shape(app.preview_shape));
            }
        }
#endif

        BeginDrawing(); {
            ClearBackground(WHITE);
            rlDisableBackfaceCulling();

            draw_shapes();

            if (app.edit_mode == EDIT_MODE_SELECT)
                draw_highlighted_shape_edit_widgets();

            //draw_side_panel();

            if (app.edit_mode == EDIT_MODE_NEW_SHAPE && !app.skip_preview) {
                draw_shape_preview();
                draw_shape_preview_icon();
            }

            if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_LASSO) {
                for (size_t i = 0; i < app.lasso.count; i++) {
                    // DrawCircleV(app.lasso.items[i], 5, BLACK);
                    int prev = i == 0 ? app.lasso.count - 1 : i - 1;
                    DrawLineV(app.lasso.items[prev], app.lasso.items[i], BLACK);
                }
            }
            if (app.new_shape_substate == NEW_SHAPE_SUBSTATE_GESTURE || IsKeyDown(KEY_L)) {
                for (size_t i = 0; i < app.samples.count; i++) {
                    DrawCircleV(app.samples.items[i].position, 5, RED);
                }

                if (1) { // this will show the resample points
                    float max_time = -FLT_MAX;
                    float min_time =  FLT_MAX;
                    for (size_t i = 0; i < app.current_gesture.resamples.count; i++) {
                        float f = app.current_gesture.resamples.items[i].time_fraction;
                        if (f < min_time) min_time = f;
                        if (f > max_time) max_time = f;
                    }
                    for (size_t i = 0; i < app.current_gesture.resamples.count; i++) {
                        float time_fraction = app.current_gesture.resamples.items[i].time_fraction;
                        Vector2 start = app.current_gesture.resamples.items[i].position;
                        //Color c = ColorFromHSV(360*(time_fraction)+270, 1.0, 1.0);
                        //Color c = ColorFromHSV(360*(time_fraction/(max_time - min_time)), 1.0, 1.0);
                        //Color c = plasma_color(time_fraction/(max_time-min_time));
                        Color c = viridis_color(time_fraction/(max_time-min_time));
                        c.a = 200;
                        DrawCircleV(start, 5, c);
                        //Vector2 end = Vector2Add(start, Vector2Scale(app.current_gesture.vectors.items[i], 1));
                        //DrawLineV(start, end, BLACK);
                    }
                }
            }

            DrawText("gesture to match:", 10, 10, 42, BLACK);
            draw_gesture_pattern(app.gesture_textures[gesture_to_match]);
            if (study_state == STUDY_STATE_TESTING) {
                DrawText(TextFormat("%s (%d/%d)", matched_correctly ? "match" : "mismatch", app.stats.count, TEST_COUNT),
                        10, 10+42, 42, matched_correctly ? GREEN : RED);
            } else {
                DrawText(TextFormat("%s", matched_correctly ? "match" : "mismatch"),
                        10, 10+42, 42, matched_correctly ? GREEN : RED);
            }

            Vector2 study_state_text_pos = {10, GetScreenHeight()-45};
            switch (study_state) {
            case STUDY_STATE_PRACTICE:
                DrawText("study state: practice", study_state_text_pos.x, study_state_text_pos.y, 42, BLACK);
            break;    
            case STUDY_STATE_TESTING:
                DrawText("study state: testing", study_state_text_pos.x, study_state_text_pos.y, 42, BLACK);
            break;
            case STUDY_STATE_DONE:
                DrawText("study state: done", study_state_text_pos.x, study_state_text_pos.y, 42, BLACK);
            break;
            default: UNREACHABLE("test state unreachable");
            }
        } EndDrawing();

        app.skip_preview = false;

        if (study_state == STUDY_STATE_DONE) break;
    }
    CloseWindow();
    return 0;
}
