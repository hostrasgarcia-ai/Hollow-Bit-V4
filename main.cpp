#include "bn_core.h"
#include "bn_keypad.h"
#include "bn_fixed.h"
#include "bn_algorithm.h"
#include "bn_math.h"
#include "bn_vector.h"
#include "bn_optional.h"
#include "bn_sprite_ptr.h"
#include "bn_regular_bg_ptr.h"
#include "bn_sound_items.h"
#include "bn_bg_palettes.h"
#include "bn_sprite_palettes.h"
#include "bn_colors.h"

#include "bn_sprite_items_hero.h"
#include "bn_sprite_items_enemy.h"
#include "bn_sprite_items_flyer.h"
#include "bn_sprite_items_spark.h"
#include "bn_sprite_items_slashfx.h"
#include "bn_sprite_items_silk.h"
#include "bn_sprite_items_paused.h"
#include "bn_sprite_items_life.h"
#include "bn_sprite_items_title.h"
#include "bn_sprite_items_selector.h"
#include "bn_regular_bg_items_background.h"
#include "bn_regular_bg_items_background2.h"
#include "bn_regular_bg_items_menu.h"
#include "bn_regular_bg_items_controls.h"
#include "bn_regular_bg_items_credits.h"

// Coordenadas del mundo: (0, 0) es el centro del fondo (512x256).
// Pantalla GBA: 240x160. x crece a la derecha, y crece hacia abajo.

namespace
{
    struct platform
    {
        int x1;
        int x2;
        int top;
    };

    constexpr int kind_crawler = 0;   // terrestre: patrulla
    constexpr int kind_flyer = 1;     // volador: persigue a Hornet si se acerca

    struct enemy_spawn
    {
        int kind;
        int x;
        int y;      // terrestre: altura de los pies; volador: altura del centro
        int min_x;
        int max_x;
    };

    // Plataformas (deben coincidir con lo dibujado en cada fondo)
    constexpr platform zone1_platforms[] = {
        { -156, -76, 12 },
        {    4,  84, -8 },
        {  124, 204, -28 },
    };

    constexpr platform zone2_platforms[] = {
        { -186, -126, 24 },
        {  -56,   14, 4 },
        {   74,  144, -16 },
    };

    // Enemigos de cada zona
    constexpr enemy_spawn zone1_enemies[] = {
        { kind_crawler, -60, 48, -100, 20 },
        { kind_crawler,  40, -8,    8, 80 },
        { kind_crawler, 170, 48,  120, 225 },
        { kind_crawler, 160, -28, 130, 200 },
        { kind_flyer,   -20, -50, -120, 225 },
    };

    constexpr enemy_spawn zone2_enemies[] = {
        { kind_crawler, -90, 48, -120, -30 },
        { kind_crawler, -20,  4,  -52, 10 },
        { kind_crawler, 150, 48,   60, 225 },
        { kind_flyer,  -100, -50, -200, 40 },
        { kind_flyer,   120, -50,   40, 225 },
    };

    constexpr int platform_count = 3;
    constexpr int enemy_count = 5;

    constexpr int ground_top = 48;       // altura del suelo
    constexpr int feet_offset = 30;      // del centro del sprite de Hornet a sus pies
    constexpr int enemy_center_offset = 16;
    constexpr int edge_limit = 240;
    constexpr int camera_limit = 136;    // 256 - 120

    constexpr bn::fixed gravity = 0.25;
    constexpr bn::fixed jump_speed = -5;
    constexpr bn::fixed pogo_speed = -4.5;
    constexpr bn::fixed move_speed = 1.5;
    constexpr bn::fixed dash_speed = 4;
    constexpr bn::fixed enemy_speed = 0.4;
    constexpr bn::fixed flyer_speed_x = 0.6;
    constexpr bn::fixed flyer_speed_y = 0.4;

    constexpr int max_lives = 5;
    constexpr int max_silk = 6;
    constexpr int silk_to_heal = 3;
    constexpr int invulnerable_frames = 90;
    constexpr int dash_frames = 10;
    constexpr int dash_cooldown_frames = 50;

    // Cuadros de la hoja de sprites de Hornet
    constexpr int frame_idle = 0;
    constexpr int frame_walk_first = 1;   // 1..4
    constexpr int walk_frames = 4;
    constexpr int frame_jump_up = 5;
    constexpr int frame_jump_mid = 6;
    constexpr int frame_jump_down = 7;
    constexpr int walk_wait = 6;          // updates entre cuadros
    constexpr int frame_attack_first = 8; // 8..11
    constexpr int attack_frames = 4;
    constexpr int attack_wait = 4;        // updates entre cuadros del ataque
    constexpr int frame_dash_first = 12;  // 12..15

    struct enemy
    {
        enemy(const enemy_spawn& spawn) :
            sprite(spawn.kind == kind_flyer ?
                   bn::sprite_items::flyer.create_sprite(spawn.x, spawn.y) :
                   bn::sprite_items::enemy.create_sprite(spawn.x, spawn.y - enemy_center_offset)),
            flying(spawn.kind == kind_flyer),
            x(spawn.x),
            y(spawn.y),
            home_y(spawn.y),
            min_x(spawn.min_x),
            max_x(spawn.max_x),
            hp(spawn.kind == kind_flyer ? 1 : 2)
        {
        }

        bn::sprite_ptr sprite;
        bool flying;
        bn::fixed x;
        bn::fixed y;
        int home_y;
        int min_x;
        int max_x;
        int dir = 1;
        int hp;
        int flash = 0;
        bn::fixed knock = 0;
        int last_hit_id = -1;
        bool alive = true;
        int anim = 0;
    };

    bool overlaps(bn::fixed ax1, bn::fixed ax2, bn::fixed ay1, bn::fixed ay2,
                  bn::fixed bx1, bn::fixed bx2, bn::fixed by1, bn::fixed by2)
    {
        return ax1 < bx2 && ax2 > bx1 && ay1 < by2 && ay2 > by1;
    }

    // Fundido a negro de toda la pantalla (0 = normal, 1 = negro)
    void set_screen_fade(bn::fixed intensity)
    {
        bn::bg_palettes::set_fade(bn::colors::black, intensity);
        bn::sprite_palettes::set_fade(bn::colors::black, intensity);
    }
}

int main()
{
    bn::core::init();

    // Menú principal: arriba/abajo para elegir, A o START para confirmar
    {
        constexpr int option_y[3] = { 16, 32, 48 };   // posición en pantalla de JUGAR, CONTROLES y CREDITOS

        bn::optional<bn::regular_bg_ptr> menu_bg = bn::regular_bg_items::menu.create_bg(0, 0);
        bn::sprite_ptr selector_left = bn::sprite_items::selector.create_sprite(-54, option_y[0]);
        bn::sprite_ptr selector_right = bn::sprite_items::selector.create_sprite(54, option_y[0]);
        selector_right.set_horizontal_flip(true);

        int selected = 0;
        int menu_screen = 0;  // 0 = menú, 1 = controles, 2 = créditos

        while(true)
        {
            if(menu_screen == 0)
            {
                if(bn::keypad::up_pressed() && selected > 0)
                {
                    --selected;
                }
                else if(bn::keypad::down_pressed() && selected < 2)
                {
                    ++selected;
                }

                selector_left.set_y(option_y[selected]);
                selector_right.set_y(option_y[selected]);

                if(bn::keypad::a_pressed() || bn::keypad::start_pressed())
                {
                    if(selected == 0)
                    {
                        break;
                    }

                    menu_screen = selected;
                    menu_bg.reset();
                    selector_left.set_visible(false);
                    selector_right.set_visible(false);

                    if(menu_screen == 1)
                    {
                        menu_bg = bn::regular_bg_items::controls.create_bg(0, 0);
                    }
                    else
                    {
                        menu_bg = bn::regular_bg_items::credits.create_bg(0, 0);
                    }
                }
            }
            else if(bn::keypad::b_pressed() || bn::keypad::a_pressed() || bn::keypad::start_pressed())
            {
                menu_screen = 0;
                menu_bg.reset();
                menu_bg = bn::regular_bg_items::menu.create_bg(0, 0);
                selector_left.set_visible(true);
                selector_right.set_visible(true);
            }

            bn::core::update();
        }
    }

    bn::optional<bn::regular_bg_ptr> bg;
    bn::sprite_ptr hero = bn::sprite_items::hero.create_sprite(0, 0);
    hero.set_horizontal_flip(true);  // la hoja de sprites mira a la izquierda; empieza mirando a la derecha

    bn::vector<enemy, enemy_count> enemies;
    bn::vector<bn::sprite_ptr, max_lives> masks;
    bn::vector<bn::sprite_ptr, max_silk> silk_pips;
    bn::vector<bn::sprite_ptr, 2> title_sprites;
    bn::vector<bn::sprite_ptr, 4> sparks;
    bn::fixed spark_x[4] = { 0, 0, 0, 0 };
    bn::fixed spark_y[4] = { 0, 0, 0, 0 };
    int spark_timer[4] = { 0, 0, 0, 0 };
    int title_timer = 0;

    for(int i = 0; i < max_lives; ++i)
    {
        masks.push_back(bn::sprite_items::life.create_sprite(-108 + i * 14, -68));
    }

    for(int i = 0; i < max_silk; ++i)
    {
        silk_pips.push_back(bn::sprite_items::silk.create_sprite(-108 + i * 9, -56));
    }

    for(int i = 0; i < 4; ++i)
    {
        sparks.push_back(bn::sprite_items::spark.create_sprite(0, 0));
        sparks[i].set_visible(false);
    }

    bn::sprite_ptr slash_fx = bn::sprite_items::slashfx.create_sprite(0, 0);
    slash_fx.set_visible(false);

    bn::sprite_ptr pause_sprite = bn::sprite_items::paused.create_sprite(0, 0);
    pause_sprite.set_visible(false);

    int zone = 0;
    int lives = max_lives;
    int silk = 0;
    int invulnerable = 0;
    bn::fixed x = -200;
    bn::fixed feet_y = ground_top;
    bn::fixed vy = 0;
    bool on_ground = true;
    bool facing_right = true;
    int jumps_left = 1;
    int walk_counter = 0;
    bool attacking = false;
    int attack_timer = 0;
    int attack_dir = 0;       // 0 = adelante, 1 = arriba, 2 = abajo
    int attack_id = 0;
    bool dashing = false;
    int dash_timer = 0;
    int dash_cooldown = 0;
    bool dying = false;
    int death_timer = 0;
    int fade_in_timer = 0;

    auto refresh_masks = [&]()
    {
        for(int i = 0; i < max_lives; ++i)
        {
            masks[i].set_tiles(bn::sprite_items::life.tiles_item(), i < lives ? 0 : 1);
        }
    };

    auto refresh_silk = [&]()
    {
        for(int i = 0; i < max_silk; ++i)
        {
            silk_pips[i].set_tiles(bn::sprite_items::silk.tiles_item(), i < silk ? 1 : 0);
        }
    };

    auto spawn_spark = [&](bn::fixed world_x, bn::fixed world_y)
    {
        for(int i = 0; i < 4; ++i)
        {
            if(spark_timer[i] == 0)
            {
                spark_timer[i] = 12;
                spark_x[i] = world_x;
                spark_y[i] = world_y;
                sparks[i].set_visible(true);
                break;
            }
        }
    };

    auto show_title = [&]()
    {
        title_sprites.clear();
        bn::sprite_ptr title_left = bn::sprite_items::title.create_sprite(-32, -56);
        title_left.set_tiles(bn::sprite_items::title.tiles_item(), 0);
        title_sprites.push_back(title_left);
        bn::sprite_ptr title_right = bn::sprite_items::title.create_sprite(32, -56);
        title_right.set_tiles(bn::sprite_items::title.tiles_item(), 1);
        title_sprites.push_back(title_right);
        title_timer = 200;
    };

    auto load_zone = [&](int new_zone)
    {
        zone = new_zone;
        bg.reset();  // libera la VRAM del fondo anterior antes de cargar el nuevo
        enemies.clear();

        if(zone == 0)
        {
            bg = bn::regular_bg_items::background.create_bg(0, 0);

            for(int i = 0; i < enemy_count; ++i)
            {
                enemies.emplace_back(zone1_enemies[i]);
            }
        }
        else
        {
            bg = bn::regular_bg_items::background2.create_bg(0, 0);

            for(int i = 0; i < enemy_count; ++i)
            {
                enemies.emplace_back(zone2_enemies[i]);
            }
        }
    };

    auto restart_game = [&]()
    {
        lives = max_lives;
        silk = 0;
        invulnerable = 60;
        x = zone == 0 ? bn::fixed(-200) : bn::fixed(-edge_limit + 8);
        feet_y = ground_top;
        vy = 0;
        on_ground = true;
        jumps_left = 1;
        attacking = false;
        attack_timer = 0;
        dashing = false;
        dash_timer = 0;
        dash_cooldown = 0;
        title_sprites.clear();
        title_timer = 0;
        load_zone(zone);
        refresh_masks();
        refresh_silk();
    };

    load_zone(0);
    refresh_masks();
    refresh_silk();

    while(true)
    {
        // Secuencia de muerte: Hornet cae parpadeando, la pantalla se funde a negro
        // y reaparece al inicio de la zona con todas sus máscaras
        if(dying)
        {
            ++death_timer;
            vy += gravity;
            feet_y += vy;
            hero.set_tiles(bn::sprite_items::hero.tiles_item(), frame_jump_down);
            hero.set_visible((death_timer / 3) % 2 == 0);
            slash_fx.set_visible(false);

            if(death_timer > 50)
            {
                set_screen_fade(bn::min(bn::fixed(1), bn::fixed(death_timer - 50) / 40));
            }

            if(death_timer >= 100)
            {
                dying = false;
                restart_game();
                hero.set_visible(true);
                fade_in_timer = 30;
                set_screen_fade(1);
            }

            bn::fixed death_camera_x = bn::clamp(x, bn::fixed(-camera_limit), bn::fixed(camera_limit));
            bg->set_x(-death_camera_x);
            hero.set_position(x - death_camera_x, feet_y - feet_offset);

            for(enemy& e : enemies)
            {
                if(e.flying)
                {
                    e.sprite.set_position(e.x - death_camera_x, e.y);
                }
                else
                {
                    e.sprite.set_position(e.x - death_camera_x, e.y - enemy_center_offset);
                }
            }

            bn::core::update();
            continue;
        }

        // Pausa con START
        if(bn::keypad::start_pressed())
        {
            pause_sprite.set_visible(true);

            do
            {
                bn::core::update();
            }
            while(! bn::keypad::start_pressed());

            pause_sprite.set_visible(false);
        }

        // Fundido de entrada tras reaparecer
        if(fade_in_timer > 0)
        {
            --fade_in_timer;
            set_screen_fade(bn::fixed(fade_in_timer) / 30);
        }

        const platform* platforms = zone == 0 ? zone1_platforms : zone2_platforms;

        // Dash (botón L)
        if(dash_cooldown > 0)
        {
            --dash_cooldown;
        }

        if(bn::keypad::l_pressed() && ! dashing && dash_cooldown == 0)
        {
            dashing = true;
            dash_timer = 0;
            dash_cooldown = dash_cooldown_frames;
            vy = 0;
        }

        // Movimiento horizontal
        bool moving = false;

        if(dashing)
        {
            x += facing_right ? dash_speed : -dash_speed;
            ++dash_timer;

            if(dash_timer >= dash_frames)
            {
                dashing = false;
            }
        }
        else if(bn::keypad::left_held())
        {
            x -= move_speed;
            hero.set_horizontal_flip(false);
            facing_right = false;
            moving = true;
        }
        else if(bn::keypad::right_held())
        {
            x += move_speed;
            hero.set_horizontal_flip(true);
            facing_right = true;
            moving = true;
        }

        x = bn::clamp(x, bn::fixed(-edge_limit), bn::fixed(edge_limit));

        // Paso a la siguiente zona al llegar al borde derecho
        if(zone == 0 && x >= edge_limit - 4)
        {
            x = -edge_limit + 8;
            feet_y = ground_top;
            vy = 0;
            on_ground = true;
            dashing = false;
            load_zone(1);
            platforms = zone2_platforms;
            show_title();  // "MOSS GROTTO" arriba al entrar a la zona nueva
        }

        // Salto y doble salto (botón B)
        if(bn::keypad::b_pressed() && ! dashing)
        {
            if(on_ground)
            {
                vy = jump_speed;
                on_ground = false;
                jumps_left = 1;
                bn::sound_items::jump.play();
            }
            else if(jumps_left > 0)
            {
                vy = jump_speed;
                --jumps_left;
                bn::sound_items::jump.play();
            }
        }

        // Ataque (botón A): con arriba golpea arriba; con abajo en el aire, abajo
        if(bn::keypad::a_pressed() && ! attacking)
        {
            attacking = true;
            attack_timer = 0;
            ++attack_id;

            if(bn::keypad::up_held())
            {
                attack_dir = 1;
            }
            else if(bn::keypad::down_held() && ! on_ground)
            {
                attack_dir = 2;
            }
            else
            {
                attack_dir = 0;
            }

            bn::sound_items::slash.play();
        }

        // Curar (botón R): gasta 3 de seda y recupera una máscara
        if(bn::keypad::r_pressed() && silk >= silk_to_heal && lives < max_lives)
        {
            silk -= silk_to_heal;
            ++lives;
            invulnerable = 30;
            refresh_masks();
            refresh_silk();
        }

        // Gravedad y colisiones (solo se aterriza cayendo); durante el dash no hay gravedad
        bn::fixed previous_feet_y = feet_y;

        if(dashing)
        {
            vy = 0;
        }
        else
        {
            vy += gravity;
            feet_y += vy;
            on_ground = false;

            if(vy >= 0)
            {
                int best_top = 100000;

                if(previous_feet_y <= ground_top && feet_y >= ground_top)
                {
                    best_top = ground_top;
                }

                for(int i = 0; i < platform_count; ++i)
                {
                    const platform& p = platforms[i];

                    if(x >= p.x1 && x <= p.x2 && previous_feet_y <= p.top && feet_y >= p.top)
                    {
                        best_top = bn::min(best_top, p.top);
                    }
                }

                if(best_top != 100000)
                {
                    feet_y = best_top;
                    vy = 0;
                    on_ground = true;
                    jumps_left = 1;
                }
            }
        }

        // Enemigos: los terrestres patrullan; los voladores persiguen si Hornet se acerca
        for(enemy& e : enemies)
        {
            if(! e.alive)
            {
                continue;
            }

            ++e.anim;

            if(e.flash > 0)
            {
                --e.flash;
            }

            if(e.knock != 0)
            {
                e.x += e.knock;
                e.knock *= bn::fixed(0.8);

                if(bn::abs(e.knock) < bn::fixed(0.2))
                {
                    e.knock = 0;
                }
            }

            if(e.flying)
            {
                bn::fixed dx = x - e.x;
                bn::fixed dy = (feet_y - 14) - e.y;

                if(bn::abs(dx) < 90 && bn::abs(dy) < 70)
                {
                    e.x += dx > 0 ? flyer_speed_x : -flyer_speed_x;
                    e.y += dy > 0 ? flyer_speed_y : -flyer_speed_y;
                    e.dir = dx > 0 ? 1 : -1;
                }
                else
                {
                    e.x += e.dir * flyer_speed_x / 2;

                    if(e.x <= e.min_x)
                    {
                        e.dir = 1;
                    }
                    else if(e.x >= e.max_x)
                    {
                        e.dir = -1;
                    }

                    int phase = e.anim % 64;
                    int triangle = phase < 32 ? phase : 64 - phase;
                    bn::fixed target_y = e.home_y + (triangle / 4 - 4);

                    if(bn::abs(target_y - e.y) > 1)
                    {
                        e.y += target_y > e.y ? flyer_speed_y : -flyer_speed_y;
                    }
                }

                e.y = bn::min(e.y, bn::fixed(ground_top - 10));
                e.sprite.set_tiles(bn::sprite_items::flyer.tiles_item(), (e.anim / 6) % 2);
            }
            else
            {
                e.x += enemy_speed * e.dir;

                if(e.x <= e.min_x)
                {
                    e.x = e.min_x;
                    e.dir = 1;
                }
                else if(e.x >= e.max_x)
                {
                    e.x = e.max_x;
                    e.dir = -1;
                }

                e.sprite.set_tiles(bn::sprite_items::enemy.tiles_item(), (e.anim / 12) % 2);
            }

            e.x = bn::clamp(e.x, bn::fixed(-edge_limit), bn::fixed(edge_limit));
            e.sprite.set_horizontal_flip(e.dir < 0);
            e.sprite.set_visible(e.flash == 0 || (e.flash / 2) % 2 == 0);
        }

        // Ataque de Hornet: golpea a los enemigos en la zona del golpe (una vez por ataque)
        if(attacking)
        {
            bn::fixed ax1;
            bn::fixed ax2;
            bn::fixed ay1;
            bn::fixed ay2;

            if(attack_dir == 1)
            {
                ax1 = x - 20;
                ax2 = x + 20;
                ay1 = feet_y - 72;
                ay2 = feet_y - 26;
            }
            else if(attack_dir == 2)
            {
                ax1 = x - 18;
                ax2 = x + 18;
                ay1 = feet_y - 8;
                ay2 = feet_y + 34;
            }
            else
            {
                ax1 = facing_right ? x : x - 44;
                ax2 = facing_right ? x + 44 : x;
                ay1 = feet_y - 32;
                ay2 = feet_y + 2;
            }

            for(enemy& e : enemies)
            {
                if(! e.alive || e.last_hit_id == attack_id)
                {
                    continue;
                }

                bn::fixed ey1 = e.flying ? e.y - 8 : e.y - 20;
                bn::fixed ey2 = e.flying ? e.y + 8 : e.y;
                bn::fixed ex = e.flying ? 8 : 12;

                if(overlaps(ax1, ax2, ay1, ay2, e.x - ex, e.x + ex, ey1, ey2))
                {
                    e.last_hit_id = attack_id;
                    --e.hp;
                    e.flash = 10;
                    e.knock = e.x > x ? bn::fixed(3) : bn::fixed(-3);
                    spawn_spark(e.x, e.flying ? e.y : e.y - 10);

                    if(silk < max_silk)
                    {
                        ++silk;
                        refresh_silk();
                    }

                    if(attack_dir == 2)
                    {
                        vy = pogo_speed;     // rebote al golpear hacia abajo
                        jumps_left = 1;
                    }

                    if(e.hp <= 0)
                    {
                        e.alive = false;
                        e.sprite.set_visible(false);
                    }
                }
            }
        }

        // Daño: tocar a un enemigo quita una máscara (el dash da invulnerabilidad)
        if(invulnerable > 0)
        {
            --invulnerable;
        }
        else if(! dashing)
        {
            for(enemy& e : enemies)
            {
                if(! e.alive)
                {
                    continue;
                }

                bn::fixed ey1 = e.flying ? e.y - 7 : e.y - 20;
                bn::fixed ey2 = e.flying ? e.y + 7 : e.y;
                bn::fixed ex = e.flying ? 7 : 11;

                if(overlaps(x - 8, x + 8, feet_y - 28, feet_y, e.x - ex, e.x + ex, ey1, ey2))
                {
                    --lives;
                    invulnerable = invulnerable_frames;
                    vy = -3;
                    on_ground = false;
                    x += x < e.x ? -20 : 20;
                    x = bn::clamp(x, bn::fixed(-edge_limit), bn::fixed(edge_limit));
                    refresh_masks();
                    break;
                }
            }

            if(lives <= 0)
            {
                bn::sound_items::death.play();
                dying = true;
                death_timer = 0;
                vy = -4;
                attacking = false;
                title_sprites.clear();
                title_timer = 0;
            }
        }

        // Animación de Hornet
        int frame = frame_idle;

        if(dashing)
        {
            frame = frame_dash_first + (dash_timer / 3) % 4;
        }
        else if(attacking)
        {
            frame = frame_attack_first + attack_timer / attack_wait;
        }
        else if(! on_ground)
        {
            if(vy < -1)
            {
                frame = frame_jump_up;
            }
            else if(vy <= 1)
            {
                frame = frame_jump_mid;
            }
            else
            {
                frame = frame_jump_down;
            }

            walk_counter = 0;
        }
        else if(moving)
        {
            frame = frame_walk_first + (walk_counter / walk_wait) % walk_frames;
            ++walk_counter;
        }
        else
        {
            walk_counter = 0;
        }

        if(attacking)
        {
            ++attack_timer;

            if(attack_timer >= attack_frames * attack_wait)
            {
                attacking = false;
            }
        }

        hero.set_tiles(bn::sprite_items::hero.tiles_item(), frame);
        hero.set_visible(invulnerable == 0 || (invulnerable / 4) % 2 == 0);

        // Título de la zona: se queda unos segundos y parpadea al final
        if(title_timer > 0)
        {
            --title_timer;

            if(title_timer == 0)
            {
                title_sprites.clear();
            }
            else if(title_timer < 40)
            {
                bool visible = (title_timer / 5) % 2 == 0;

                for(bn::sprite_ptr& title_sprite : title_sprites)
                {
                    title_sprite.set_visible(visible);
                }
            }
        }

        // Cámara
        bn::fixed camera_x = bn::clamp(x, bn::fixed(-camera_limit), bn::fixed(camera_limit));
        bg->set_x(-camera_x);
        hero.set_position(x - camera_x, feet_y - feet_offset);

        // Arco del golpe
        if(attacking)
        {
            slash_fx.set_visible(true);
            slash_fx.set_tiles(bn::sprite_items::slashfx.tiles_item(), attack_dir);
            slash_fx.set_horizontal_flip(! facing_right);

            if(attack_dir == 1)
            {
                slash_fx.set_position(x - camera_x, feet_y - 56);
            }
            else if(attack_dir == 2)
            {
                slash_fx.set_position(x - camera_x, feet_y + 22);
            }
            else
            {
                slash_fx.set_position(x - camera_x + (facing_right ? 34 : -34), feet_y - 16);
            }
        }
        else
        {
            slash_fx.set_visible(false);
        }

        // Chispas de impacto
        for(int i = 0; i < 4; ++i)
        {
            if(spark_timer[i] > 0)
            {
                --spark_timer[i];
                sparks[i].set_tiles(bn::sprite_items::spark.tiles_item(), spark_timer[i] > 6 ? 0 : 1);
                sparks[i].set_position(spark_x[i] - camera_x, spark_y[i]);

                if(spark_timer[i] == 0)
                {
                    sparks[i].set_visible(false);
                }
            }
        }

        for(enemy& e : enemies)
        {
            if(e.flying)
            {
                e.sprite.set_position(e.x - camera_x, e.y);
            }
            else
            {
                e.sprite.set_position(e.x - camera_x, e.y - enemy_center_offset);
            }
        }

        bn::core::update();
    }
}
