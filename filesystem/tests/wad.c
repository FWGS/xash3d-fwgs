#include "filesystem_test_common.h"
#include <stdio.h>
#include "wadfile.h"

#define ORDER_WAD "test_wadorder.wad"
#define MANY_WAD  "test_wadmany.wad"
#define NUM_MANY_LUMPS 4096

typedef struct testlump_s
{
	const char *name;
	signed char type;
	const char *data;
} testlump_t;

static qboolean WriteWad( const char *path, const testlump_t *lumps, int count )
{
	FILE *f = fopen( path, "wb" );
	dwadinfo_t header;
	int filepos = sizeof( header );

	if( !f )
	{
		printf( "%s: fopen(%s) failed\n", __func__, path );
		return false;
	}

	for( int i = 0; i < count; i++ )
		filepos += strlen( lumps[i].data );

	header.ident = LittleLong( IDWAD3HEADER );
	header.numlumps = LittleLong( count );
	header.infotableofs = LittleLong( filepos );
	fwrite( &header, sizeof( header ), 1, f );

	for( int i = 0; i < count; i++ )
		fwrite( lumps[i].data, 1, strlen( lumps[i].data ), f );

	filepos = sizeof( header );

	for( int i = 0; i < count; i++ )
	{
		dlumpinfo_t info = { 0 };
		int size = strlen( lumps[i].data );

		info.filepos = LittleLong( filepos );
		info.disksize = LittleLong( size );
		info.size = LittleLong( size );
		info.type = lumps[i].type;
		strncpy( info.name, lumps[i].name, sizeof( info.name ));
		fwrite( &info, sizeof( info ), 1, f );

		filepos += size;
	}

	qboolean ok = !ferror( f );

	if( fclose( f ) != 0 || !ok )
	{
		printf( "%s: can't write %s\n", __func__, path );
		return false;
	}

	return true;
}

static qboolean CheckLump( const char *path, const char *expected )
{
	fs_offset_t len;
	byte *data = g_fs.LoadFile( path, &len, false );

	if( !expected )
	{
		if( !data )
			return true;

		printf( "%s: %s found, expected nothing\n", __func__, path );
		free( data );
		return false;
	}

	if( !data )
	{
		printf( "%s: %s not found\n", __func__, path );
		return false;
	}

	if( len != (fs_offset_t)strlen( expected ) || memcmp( data, expected, len ))
	{
		printf( "%s: %s is \"%.*s\", expected \"%s\"\n", __func__, path, (int)len, data, expected );
		free( data );
		return false;
	}

	free( data );
	return true;
}

// same names with different types, exact duplicates, mixed case and quake '*' names in no particular order
static const testlump_t order_lumps[] =
{
	{ "b", TYP_GFXPIC, "b_lmp" },
	{ "a", TYP_MIPTEX, "a_mip1" },
	{ "A", TYP_GFXPIC, "a_lmp" },
	{ "a", TYP_MIPTEX, "a_mip2" },
	{ "c*x", TYP_MIPTEX, "c_star" },
	{ "a", TYP_SCRIPT, "a_txt" },
	{ "a", TYP_MIPTEX, "a_mip3" },
	{ "b", TYP_MIPTEX, "b_mip" },
};

static int TestLumpOrder( void )
{
	// what lookups returned when lumps were sorted by insertion, duplicates and lookups without type included
	static const char *const checks[][2] =
	{
		{ "test_wadorder/a.mip", "a_mip3" },
		{ "test_wadorder/a.lmp", "a_lmp" },
		{ "test_wadorder/a.txt", "a_txt" },
		{ "test_wadorder/a", "a_mip3" },
		{ "test_wadorder/b", "b_mip" },
		{ "test_wadorder/b.mip", "b_mip" },
		{ "test_wadorder/b.lmp", "b_lmp" },
		{ "test_wadorder/c!x.mip", "c_star" },
		{ "test_wadorder/a.pal", NULL },
		{ "test_wadorder/d.mip", NULL },
	};

	for( size_t i = 0; i < ARRAYSIZE( checks ); i++ )
	{
		if( !CheckLump( checks[i][0], checks[i][1] ))
			return i + 1;
	}

	return 0;
}

static char many_names[NUM_MANY_LUMPS][16];
static char many_data[NUM_MANY_LUMPS][16];
static testlump_t many_lumps[NUM_MANY_LUMPS];

static qboolean WriteManyLumps( void )
{
	// descending names, so every lump goes before all lumps read before it
	for( int i = 0; i < NUM_MANY_LUMPS; i++ )
	{
		snprintf( many_names[i], sizeof( many_names[i] ), "l%05d", NUM_MANY_LUMPS - i );
		snprintf( many_data[i], sizeof( many_data[i] ), "%d", NUM_MANY_LUMPS - i );

		many_lumps[i].name = many_names[i];
		many_lumps[i].type = TYP_MIPTEX;
		many_lumps[i].data = many_data[i];
	}

	return WriteWad( MANY_WAD, many_lumps, NUM_MANY_LUMPS );
}

static int TestManyLumps( void )
{
	char path[64];

	for( int i = 0; i < NUM_MANY_LUMPS; i++ )
	{
		snprintf( path, sizeof( path ), "test_wadmany/l%05d.mip", NUM_MANY_LUMPS - i );

		if( !CheckLump( path, many_data[i] ))
			return 1;
	}

	if( !CheckLump( "test_wadmany/l00000.mip", NULL ))
		return 2;

	snprintf( path, sizeof( path ), "test_wadmany/l%05d.mip", NUM_MANY_LUMPS + 1 );
	if( !CheckLump( path, NULL ))
		return 3;

	if( !CheckLump( "test_wadmany/l00001.lmp", NULL ))
		return 4;

	return 0;
}

static int RunTests( void )
{
	if( !WriteWad( ORDER_WAD, order_lumps, ARRAYSIZE( order_lumps )))
		return 2;

	if( !WriteManyLumps( ))
		return 3;

	g_fs.AddGameDirectory( "./", FS_GAMEDIR_PATH );

	int ret = TestLumpOrder();

	if( ret > 0 )
		return ret + 16;

	ret = TestManyLumps();

	if( ret > 0 )
		return ret + 32;

	return 0;
}

int main( void )
{
	if( !LoadFilesystem( ))
		return 1;

	int ret = RunTests();

	// close the wads before removing them
	g_fs.ClearSearchPath();
	remove( ORDER_WAD );
	remove( MANY_WAD );

	return ret;
}
